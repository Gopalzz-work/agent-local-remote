#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/bytes.h"
#include "common/found.h"
#include "common/program.h"
#include "common/safe_text.h"
#include "platform/folder.h"

/* alr list, alr find and alr search. They print the records of the Target. See common/found.h. */

enum {
    TIME_BYTES = 80, /* GCC counts all digits that each number can have. */
    NOTE_BYTES = ALR_MAX_RESULT_TEXT_BYTES + 32,
    LINE_BYTES = ALR_MAX_RECORD_BYTES + 64,
    SECONDS_PER_DAY = 86400,
    ARGUMENT_BYTES = 8 + ALR_MAX_SEARCH_BYTES + ALR_MAX_PATTERN_BYTES + ALR_MAX_FILE_PATH_BYTES
};

/* The arguments of the request. */
struct request {
    uint16_t operation;
    bool failed; /* A text is too long. */
    size_t size;
    uint8_t arguments[ARGUMENT_BYTES];
};

/* A record that possibly did not arrive completely. */
struct records {
    size_t used;
    uint8_t data[ALR_FOUND_SIZE_BYTES + ALR_MAX_RECORD_BYTES];
};

static void add(struct request *request, const void *data, size_t size)
{
    if (size > sizeof request->arguments - request->size) {
        request->failed = true;
        return;
    }
    alr_copy(request->arguments + request->size, data, size);
    request->size += size;
}

static void add_sized(struct request *request, const char *text)
{
    uint8_t size[ALR_FOUND_SIZE_BYTES];
    const size_t length = strlen(text);
    request->failed = request->failed || length > UINT16_MAX;
    alr_put_u16(size, (uint16_t)(length & UINT16_MAX));
    add(request, size, sizeof size);
    add(request, text, length);
}

/* "2026-12-31T14:00:00Z". It uses the calendar with no call of the C library, because gmtime is not safe. The
 * year starts in March, so that the day after February 28 needs no special case. */
static void time_text(int64_t seconds, char text[TIME_BYTES])
{
    if (seconds < 0 || seconds > INT64_C(253402300799)) {
        /* A text that is too long is cut. */
        (void)snprintf(text, TIME_BYTES, "-");
        return;
    }
    const uint32_t second = (uint32_t)(seconds % SECONDS_PER_DAY);
    const uint32_t days = (uint32_t)(seconds / SECONDS_PER_DAY) + 719468U;
    const uint32_t era = days / 146097U;
    const uint32_t day = days % 146097U;
    const uint32_t year = (day - day / 1460U + day / 36524U - day / 146096U) / 365U;
    const uint32_t rest = day - (365U * year + year / 4U - year / 100U);
    const uint32_t month = (5U * rest + 2U) / 153U;
    /* A text that is too long is cut. */
    (void)snprintf(text, TIME_BYTES, "%04" PRIu32 "-%02" PRIu32 "-%02" PRIu32 "T%02" PRIu32 ":%02" PRIu32 ":%02" PRIu32 "Z",
                   year + era * 400U + (month > 9U ? 1U : 0U), month < 10U ? month + 3U : month - 9U,
                   rest - (153U * month + 2U) / 5U + 1U, second / 3600U, second / 60U % 60U, second % 60U);
}

static uint64_t get_u64(const uint8_t *bytes)
{
    return ((uint64_t)alr_get_u32(bytes) << 32U) | alr_get_u32(bytes + 4);
}

/* A line that grows. */
struct line {
    size_t used;
    uint8_t text[LINE_BYTES];
};

static void put(struct line *line, const void *data, size_t size)
{
    const size_t space = sizeof line->text - line->used;
    const size_t count = size < space ? size : space;
    alr_copy(line->text + line->used, data, count);
    line->used += count;
}

static void put_text(struct line *line, const char *text)
{
    put(line, text, strlen(text));
}

/* A Linux name can have a line end or a tab in it. That would look like another entry. */
static void put_name(struct line *line, const uint8_t *name, size_t size)
{
    const size_t start = line->used;
    put(line, name, size);
    line->used = start + alr_safe_bytes(line->text + start, line->used - start, ALR_SAFE_NAME);
}

static const char *kind_name(uint8_t number)
{
    static const char *const kinds[] = {"other", "file", "folder", "link", "special"};
    return kinds[number < sizeof kinds / sizeof kinds[0] ? number : 0];
}

/* The part of the line from <start> as a value for JSON. */
static void put_value(const char *name, const struct line *line, size_t start)
{
    alr_output_row_text(name, line->text + start, line->used - start);
}

static void start_row(uint16_t operation)
{
    alr_output_list(operation == ALR_OPERATION_SEARCH ? "matches" : "entries");
    alr_output_row();
}

static bool print_list(struct line *line, const uint8_t *record, size_t size)
{
    enum { NUMBERS_BYTES = 128 };
    char numbers[NUMBERS_BYTES];
    char time[TIME_BYTES];
    if (size < ALR_LIST_HEADER_BYTES) {
        return false;
    }
    const char *kind = kind_name(record[0]);
    time_text((int64_t)get_u64(record + 9), time);
    start_row(ALR_OPERATION_LIST);
    alr_output_row_known("kind", kind);
    if (record[0] == ALR_ENTRY_FILE) {
        alr_output_row_number("bytes", get_u64(record + 1));
        /* A text that is too long is cut. */
        (void)snprintf(numbers, sizeof numbers, "\t%" PRIu64 "\t%s\t", get_u64(record + 1), time);
    } else {
        alr_output_row_null("bytes");
        /* A text that is too long is cut. */
        (void)snprintf(numbers, sizeof numbers, "\t-\t%s\t", time);
    }
    alr_output_row_known("modified", strcmp(time, "-") == 0 ? "" : time);
    put_text(line, kind);
    put_text(line, numbers);
    const size_t start = line->used;
    put_name(line, record + ALR_LIST_HEADER_BYTES, size - ALR_LIST_HEADER_BYTES);
    put_value("name", line, start);
    return true;
}

static bool print_find(struct line *line, const uint8_t *record, size_t size)
{
    if (size < ALR_FIND_HEADER_BYTES) {
        return false;
    }
    put_name(line, record + ALR_FIND_HEADER_BYTES, size - ALR_FIND_HEADER_BYTES);
    start_row(ALR_OPERATION_FIND);
    alr_output_row_known("kind", kind_name(record[0]));
    put_value("path", line, 0);
    put_text(line, record[0] == ALR_ENTRY_FOLDER ? "/" : "");
    return true;
}

static bool print_search(struct line *line, const uint8_t *record, size_t size)
{
    char number[TIME_BYTES];
    if (size < ALR_SEARCH_HEADER_BYTES) {
        return false;
    }
    const uint32_t flags = record[0];
    const size_t length = alr_get_u16(record + 5);
    if (length > size - ALR_SEARCH_HEADER_BYTES) {
        return false;
    }
    const uint8_t *path = record + ALR_SEARCH_HEADER_BYTES;
    /* A text that is too long is cut. */
    (void)snprintf(number, sizeof number, ":%" PRIu32 ":", alr_get_u32(record + 1));
    const bool cut_start = (flags & (uint32_t)ALR_FOUND_CUT_START) != 0;
    const bool cut_end = (flags & (uint32_t)ALR_FOUND_CUT_END) != 0;
    put_name(line, path, length);
    start_row(ALR_OPERATION_SEARCH);
    put_value("path", line, 0);
    alr_output_row_number("line", alr_get_u32(record + 1));
    alr_output_row_text("text", path + length, size - ALR_SEARCH_HEADER_BYTES - length);
    alr_output_row_bool("cutStart", cut_start);
    alr_output_row_bool("cutEnd", cut_end);
    put_text(line, number);
    put_text(line, cut_start ? "..." : "");
    put(line, path + length, size - ALR_SEARCH_HEADER_BYTES - length);
    put_text(line, cut_end ? "..." : "");
    return true;
}

static bool print_record(uint16_t operation, const uint8_t *record, size_t size)
{
    struct line line = {.used = 0};
    bool correct = false;
    if (operation == ALR_OPERATION_LIST) {
        correct = print_list(&line, record, size);
    } else if (operation == ALR_OPERATION_FIND) {
        correct = print_find(&line, record, size);
    } else {
        correct = print_search(&line, record, size);
    }
    put_text(&line, "\n");
    return correct && alr_output_write(ALR_OUTPUT_STDOUT, line.text, line.used);
}

/* Takes a part of the data and prints each complete record. */
static bool take(struct records *records, uint16_t operation, const uint8_t *data, size_t size)
{
    size_t taken = 0;
    while (taken < size) {
        const size_t wanted = records->used < ALR_FOUND_SIZE_BYTES
                                  ? ALR_FOUND_SIZE_BYTES
                                  : (size_t)ALR_FOUND_SIZE_BYTES + alr_get_u16(records->data);
        if (wanted > sizeof records->data) {
            return false;
        }
        const size_t missing = wanted - records->used;
        const size_t part = missing < size - taken ? missing : size - taken;
        alr_copy(records->data + records->used, data + taken, part);
        records->used += part;
        taken += part;
        if (records->used > ALR_FOUND_SIZE_BYTES && records->used == (size_t)ALR_FOUND_SIZE_BYTES + alr_get_u16(records->data)) {
            if (!print_record(operation, records->data + ALR_FOUND_SIZE_BYTES, records->used - ALR_FOUND_SIZE_BYTES)) {
                return false;
            }
            records->used = 0;
        } else if (part == 0) {
            return false; /* An empty record. */
        }
    }
    return true;
}

static int print_end(uint16_t operation, const struct alr_result *result)
{
    char note[NOTE_BYTES] = "";
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    alr_output_list(operation == ALR_OPERATION_SEARCH ? "matches" : "entries");
    alr_output_data_number("count", result->code);
    if (result->text[0] != '\0') {
        alr_output_data_text("note", result->text);
        /* A text that is too long is cut. */
        (void)snprintf(note, sizeof note, "note: %s\n", result->text);
    } else if (result->code == 0) {
        /* A text that is too long is cut. */
        (void)snprintf(note, sizeof note, "nothing found\n");
    }
    return alr_output_write(ALR_OUTPUT_STDERR, (const uint8_t *)note, strlen(note)) ? 0 : ALR_EXIT_ERROR;
}

static int receive(const char *target, const struct request *request)
{
    static struct records records;
    struct alr_stream *stream = alr_client_request(request->operation, target, request->arguments, request->size);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        struct alr_chunk chunk;
        const bool moved = alr_stream_peek(stream, &chunk);
        if (moved) {
            if (!take(&records, request->operation, chunk.data, chunk.size)) {
                return alr_program_error("The output cannot be written, or the answer of the Target is damaged.");
            }
            alr_stream_consume(stream, chunk.size);
        }
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    return print_end(request->operation, result);
}

static int run(const char *target, const struct request *request)
{
    if (target[0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    if (request->failed) {
        return alr_program_error("An argument is too long.");
    }
    const int code = alr_client_open() ? receive(target, request) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}

int alr_command_list(const struct alr_arguments *arguments)
{
    static struct request request = {.operation = ALR_OPERATION_LIST};
    static const char header[] = "kind\tbytes\tmodified\tname\n";
    if (!alr_client_only_root(arguments, 2)) {
        return ALR_EXIT_USAGE;
    }
    add(&request, arguments->values[1], strlen(arguments->values[1]));
    if (!alr_output_write(ALR_OUTPUT_STDOUT, (const uint8_t *)header, sizeof header - 1)) {
        return ALR_EXIT_ERROR;
    }
    return run(arguments->values[0], &request);
}

int alr_command_find(const struct alr_arguments *arguments)
{
    static struct request request = {.operation = ALR_OPERATION_FIND};
    if (!alr_client_only_root(arguments, 3)) {
        return ALR_EXIT_USAGE;
    }
    add_sized(&request, arguments->values[2]);
    add(&request, arguments->values[1], strlen(arguments->values[1]));
    return run(arguments->values[0], &request);
}

int alr_command_search(const struct alr_arguments *arguments)
{
    static struct request request = {.operation = ALR_OPERATION_SEARCH};
    uint8_t flags = 0;
    const char *files = "";
    if (arguments->count < 3) {
        return ALR_EXIT_USAGE;
    }
    for (int i = 3; i < arguments->count; i++) {
        if (strcmp(arguments->values[i], "--ignore-case") == 0) {
            flags = ALR_SEARCH_IGNORE_CASE;
        } else if (strcmp(arguments->values[i], "--files") == 0 && i + 1 < arguments->count &&
                   arguments->values[i + 1][0] != '\0') {
            i++;
            files = arguments->values[i];
        } else if (!alr_client_root_option(arguments->values[i])) {
            return ALR_EXIT_USAGE;
        }
    }
    add(&request, &flags, 1);
    add_sized(&request, arguments->values[2]);
    add_sized(&request, files);
    add(&request, arguments->values[1], strlen(arguments->values[1]));
    return run(arguments->values[0], &request);
}
