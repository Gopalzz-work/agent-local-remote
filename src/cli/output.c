#include "cli/output.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/json.h"
#include "common/bytes.h"
#include "common/limits.h"
#include "common/program.h"
#include "platform/files.h"
#include "platform/records.h"

/* Each (void) before a printf, fputs or fputc in this file has the same reason: for stdout, ferror finds each error at
 * the end. A closed stderr changes nothing, because the exit code reports the error. */

/* A UTF-8 character has up to 3 bytes after the first one. */
enum { CHANNELS = 2, MORE_BYTES = 3, NAME_BYTES = 80 };

struct channel {
    uint64_t total;
    size_t head_used;
    size_t tail_used;
    size_t tail_end; /* The next byte goes here. <tail> is a ring. */
    bool head_full;
    bool cut;
    bool saved; /* The file has all output until now. */
    struct alr_record file;
    char path[ALR_MAX_PATH_BYTES];
    uint8_t head[ALR_OUTPUT_HEAD_BYTES + MORE_BYTES];
    uint8_t tail[ALR_OUTPUT_TAIL_BYTES];
};

struct data {
    const char *name;
    bool is_text;
    uint64_t number;
    char text[ALR_MAX_RESULT_TEXT_BYTES + 1];
};

/* The list in the JSON object. */
enum list_state { NO_LIST, LIST_EMPTY, LIST_IN_ROW };

static struct {
    struct alr_output_options options;
    enum list_state list;
    bool row_empty; /* The object of the row has no value yet. */
    char folder[ALR_MAX_PATH_BYTES];
    bool failed;
    bool line_open; /* The last output did not end with a line end. */
    bool remote;
    uint32_t remote_code;
    size_t data_count;
    struct data data[ALR_MAX_OUTPUT_DATA];
    struct channel channels[CHANNELS];
} output;

static const char *const channel_names[CHANNELS] = {"stdout", "stderr"};

static bool continues_character(uint8_t byte)
{
    return ((uint32_t)byte & 0xC0U) == 0x80U;
}

static void print(size_t index, const uint8_t *data, size_t size)
{
    FILE *file = index == ALR_OUTPUT_STDERR ? stderr : stdout;
    if (size == 0) {
        return;
    }
    if (fwrite(data, 1, size, file) != size || fflush(file) != 0) {
        output.failed = true;
    }
    output.line_open = data[size - 1] != '\n';
}

/* The number of bytes that still belong to the start. The start never ends inside a character. */
static size_t head_part(const struct channel *channel, const uint8_t *data, size_t size)
{
    size_t count = 0;
    while (count < size && !channel->head_full) {
        const size_t used = channel->head_used + count;
        if (used >= sizeof channel->head || (used >= ALR_OUTPUT_HEAD_BYTES && !continues_character(data[count]))) {
            break;
        }
        count++;
    }
    return count;
}

static bool create_file(size_t index)
{
    struct channel *channel = &output.channels[index];
    char time[ALR_TIME_BYTES];
    char name[NAME_BYTES];
    if (!alr_folder_create(output.folder) || !alr_record_time(time, sizeof time)) {
        return false;
    }
    /* Windows does not permit a colon in a file name. */
    for (size_t i = 0; time[i] != '\0'; i++) {
        if (time[i] == ':') {
            time[i] = '-';
        }
    }
    const int length =
        snprintf(name, sizeof name, "%s-%" PRIu32 "-%s.txt", time, alr_record_process(), channel_names[index]);
    return length > 0 && (size_t)length < sizeof name &&
           alr_path_join(output.folder, name, channel->path, sizeof channel->path) &&
           alr_record_create(channel->path, &channel->file);
}

/* The command continues without the file. A part of the output, for example on a full disk, has no use. */
static void drop_file(struct channel *channel)
{
    (void)alr_record_close(&channel->file); /* The file is not complete in each case. */
    (void)alr_file_remove(channel->path);   /* If it stays, its age deletes it. */
    channel->saved = false;
}

static void save(struct channel *channel, const uint8_t *data, size_t size)
{
    if (channel->saved && !alr_record_write(&channel->file, data, size)) {
        drop_file(channel);
    }
}

static void keep_tail(struct channel *channel, const uint8_t *data, size_t size)
{
    const size_t skipped = size > sizeof channel->tail ? size - sizeof channel->tail : 0;
    const size_t count = size - skipped;
    const size_t space = sizeof channel->tail - channel->tail_end;
    const size_t first = count < space ? count : space;
    alr_copy(channel->tail + channel->tail_end, data + skipped, first);
    alr_copy(channel->tail, data + skipped + first, count - first);
    channel->tail_end = (channel->tail_end + count) % sizeof channel->tail;
    const size_t used = channel->tail_used + count;
    channel->tail_used = used < sizeof channel->tail ? used : sizeof channel->tail;
}

static void add(size_t index, const uint8_t *data, size_t size)
{
    struct channel *channel = &output.channels[index];
    const size_t head = head_part(channel, data, size);
    const size_t rest = size - head;
    channel->total += size;
    if (head > 0) {
        alr_copy(channel->head + channel->head_used, data, head);
        channel->head_used += head;
        if (!output.options.json) {
            print(index, data, head);
        }
    }
    if (rest == 0) {
        return;
    }
    channel->head_full = true;
    if (!channel->cut && rest > sizeof channel->tail - channel->tail_used) {
        channel->cut = true;
        channel->saved = create_file(index);
        save(channel, channel->head, channel->head_used);
        save(channel, channel->tail, channel->tail_used); /* The ring did not turn yet. */
    }
    save(channel, data + head, rest);
    keep_tail(channel, data + head, rest);
}

/* The last part in the correct order. It does not start inside a character. */
static size_t take_tail(const struct channel *channel, uint8_t *text)
{
    const size_t capacity = sizeof channel->tail;
    const size_t start = (channel->tail_end + capacity - channel->tail_used) % capacity;
    const size_t space = capacity - start;
    const size_t first = channel->tail_used < space ? channel->tail_used : space;
    alr_copy(text, channel->tail + start, first);
    alr_copy(text + first, channel->tail, channel->tail_used - first);
    size_t skipped = 0;
    while (channel->cut && skipped < MORE_BYTES && skipped < channel->tail_used &&
           continues_character(text[skipped])) {
        skipped++;
    }
    alr_move(text, text + skipped, channel->tail_used - skipped);
    return channel->tail_used - skipped;
}

/* The line between the first and the last part. */
static size_t cut_line(const struct channel *channel, size_t tail, char *text, size_t size)
{
    const uint64_t hidden = channel->total - channel->head_used - tail;
    const char *start = channel->head[channel->head_used - 1] == '\n' ? "" : "\n";
    const int length =
        channel->saved
            ? snprintf(text, size, "%s[alr: %" PRIu64 " bytes are not shown. The full output is in %s]\n", start,
                       hidden, channel->path)
            : snprintf(text, size, "%s[alr: %" PRIu64 " bytes are not shown. The full output was not saved.]\n",
                       start, hidden);
    assert(length > 0 && (size_t)length < size);
    return length > 0 ? (size_t)length : 0;
}

static void finish_channel(size_t index)
{
    static uint8_t tail[ALR_OUTPUT_TAIL_BYTES];
    char line[ALR_MAX_PATH_BYTES + ALR_MAX_ADDRESS_BYTES];
    struct channel *channel = &output.channels[index];
    if (channel->saved && !alr_record_close(&channel->file)) {
        drop_file(channel);
    }
    const size_t tail_size = take_tail(channel, tail);
    const size_t line_size = channel->cut ? cut_line(channel, tail_size, line, sizeof line) : 0;
    if (!output.options.json) {
        print(index, (const uint8_t *)line, line_size);
        print(index, tail, tail_size);
        return;
    }
    /* print_json finds each write error. */
    (void)printf(",\"%s\":\"", channel_names[index]);
    alr_json_text(stdout, channel->head, channel->head_used);
    alr_json_text(stdout, (const uint8_t *)line, line_size);
    alr_json_text(stdout, tail, tail_size);
    (void)printf("\",\"%sCut\":%s,\"%sFile\":", channel_names[index], channel->cut ? "true" : "false",
                 channel_names[index]);
    if (channel->saved) {
        (void)fputc('"', stdout);
        alr_json_text(stdout, (const uint8_t *)channel->path, strlen(channel->path));
        (void)fputc('"', stdout);
    } else {
        (void)fputs("null", stdout);
    }
}

static void print_json_data(void)
{
    for (size_t i = 0; i < output.data_count; i++) {
        const struct data *data = &output.data[i];
        (void)printf("%s\"%s\":", i == 0 && output.list == NO_LIST ? "" : ",", data->name);
        if (data->is_text) {
            (void)fputc('"', stdout);
            alr_json_text(stdout, (const uint8_t *)data->text, strlen(data->text));
            (void)fputc('"', stdout);
        } else {
            (void)printf("%" PRIu64, data->number);
        }
    }
}

/* The members exitCode and error. The result of each printf is ignored, because ferror at the end finds each error. */
static void print_json_code(uint32_t code)
{
    static const char prefix[] = "error: ";
    const char *error = alr_program_held_errors();
    /* The login window prints its error itself. Without a text, this would look like a remote 255. */
    if (error[0] == '\0' && code == ALR_EXIT_ERROR && !output.remote) {
        error = "The command failed. The standard error of alr has the reason.";
    }
    (void)printf("\"exitCode\":%" PRIu32 ",\"error\":", code);
    if (error[0] == '\0') {
        (void)fputs("null", stdout);
    } else {
        error += strncmp(error, prefix, sizeof prefix - 1) == 0 ? sizeof prefix - 1 : 0;
        const size_t length = strlen(error);
        (void)fputc('"', stdout);
        alr_json_text(stdout, (const uint8_t *)error, length - (error[length - 1] == '\n' ? 1 : 0));
        (void)fputc('"', stdout);
    }
}

static void print_json(uint32_t code)
{
    if (output.list == NO_LIST) {
        (void)fputc('{', stdout);
        print_json_code(code);
        (void)fputs(",\"data\":{", stdout);
        print_json_data();
        (void)fputc('}', stdout);
    } else {
        (void)fputs(output.list == LIST_IN_ROW ? "}]" : "]", stdout);
        print_json_data();
        (void)fputs("},", stdout);
        print_json_code(code);
    }
    for (size_t i = 0; i < CHANNELS; i++) {
        finish_channel(i);
    }
    (void)printf("}\n");
    if (fflush(stdout) != 0 || ferror(stdout) != 0) {
        output.failed = true;
    }
}

/* Messages of alr come after the output, on their own lines. A closed stderr changes nothing: the exit
 * code reports the error. */
static void print_messages(void)
{
    const char *error = alr_program_held_errors();
    /* Some systems and shells keep only the lowest 8 bits. Then a larger code can look like an error of
     * alr, or like a success. */
    const bool note = error[0] == '\0' && output.remote && output.remote_code >= ALR_EXIT_ERROR;
    if (output.line_open && (note || error[0] != '\0')) {
        (void)fputc('\n', stderr);
    }
    (void)fputs(error, stderr);
    if (note) {
        (void)fprintf(stderr, "note: The command returned exit code %" PRIu32 " (0x%" PRIX32 ").\n",
                      output.remote_code, output.remote_code);
    }
}

void alr_output_start(const struct alr_output_options *options, const char *folder)
{
    assert(!options->json || !options->full);
    output.options = *options;
    alr_program_hold_errors();
    /* Without the folder, long output is still cut, and its line tells that it was not saved. */
    if (alr_path_join(folder, "output", output.folder, sizeof output.folder)) {
        alr_records_remove_old(output.folder, ALR_OUTPUT_KEEP_SECONDS);
    } else {
        output.folder[0] = '\0';
    }
}

int alr_output_finish(int code)
{
    if (output.options.json) {
        print_json((uint32_t)code);
        return output.failed ? ALR_EXIT_ERROR : code;
    }
    for (size_t i = 0; i < CHANNELS && !output.failed; i++) {
        finish_channel(i);
    }
    if (output.failed && alr_program_held_errors()[0] == '\0') {
        code = alr_program_error("The output cannot be written.");
    }
    print_messages();
    return code;
}

bool alr_output_is_remote(void)
{
    return output.remote;
}

bool alr_output_write(enum alr_output_channel channel, const uint8_t *data, size_t size)
{
    assert(channel == ALR_OUTPUT_STDOUT || channel == ALR_OUTPUT_STDERR);
    if (output.options.full) {
        print(channel, data, size);
    } else {
        add(channel, data, size);
    }
    return !output.failed;
}

int alr_output_text(const char *text)
{
    /* alr_output_finish reports the error. */
    return alr_output_write(ALR_OUTPUT_STDOUT, (const uint8_t *)text, strlen(text)) ? EXIT_SUCCESS
                                                                                   : ALR_EXIT_ERROR;
}

static struct data *next_data(const char *name)
{
    assert(output.data_count < ALR_MAX_OUTPUT_DATA);
    struct data *data = &output.data[output.data_count];
    output.data_count++;
    data->name = name;
    return data;
}

void alr_output_data_text(const char *name, const char *value)
{
    struct data *data = next_data(name);
    data->is_text = true;
    (void)snprintf(data->text, sizeof data->text, "%s", value); /* The header describes the limit. */
}

void alr_output_data_number(const char *name, uint64_t value)
{
    next_data(name)->number = value;
}

void alr_output_list(const char *name)
{
    if (output.options.json && output.list == NO_LIST) {
        (void)printf("{\"data\":{\"%s\":[", name); /* print_json finds each write error. */
        output.list = LIST_EMPTY;
    }
}

void alr_output_row(void)
{
    if (output.options.json) {
        assert(output.list != NO_LIST);
        (void)fputs(output.list == LIST_EMPTY ? "{" : "},{", stdout);
        output.list = LIST_IN_ROW;
        output.row_empty = true;
    }
}

/* Returns false if the value has no use. */
static bool row_name(const char *name)
{
    if (!output.options.json) {
        return false;
    }
    assert(output.list == LIST_IN_ROW);
    (void)printf("%s\"%s\":", output.row_empty ? "" : ",", name);
    output.row_empty = false;
    return true;
}

void alr_output_row_text(const char *name, const uint8_t *data, size_t size)
{
    if (row_name(name)) {
        (void)fputc('"', stdout);
        alr_json_text(stdout, data, size);
        (void)fputc('"', stdout);
    }
}

void alr_output_row_number(const char *name, uint64_t value)
{
    if (row_name(name)) {
        (void)printf("%" PRIu64, value);
    }
}

void alr_output_row_bool(const char *name, bool value)
{
    if (row_name(name)) {
        (void)fputs(value ? "true" : "false", stdout);
    }
}

void alr_output_row_null(const char *name)
{
    if (row_name(name)) {
        (void)fputs("null", stdout);
    }
}

void alr_output_row_known(const char *name, const char *text)
{
    if (text[0] == '\0') {
        alr_output_row_null(name);
    } else {
        alr_output_row_text(name, (const uint8_t *)text, strlen(text));
    }
}

int alr_output_remote_code(uint32_t code)
{
    output.remote = true;
    output.remote_code = code;
    return (int)code;
}
