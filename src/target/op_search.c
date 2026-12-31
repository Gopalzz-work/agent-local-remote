#include <string.h>

#include "common/bytes.h"
#include "platform/memory.h"
#include "target/operations_list.h"
#include "target/pattern.h"
#include "target/text.h"
#include "target/visit.h"

/* SEARCH. See common/found.h. A file with a null character in its first block is not a text, so it is not
 * searched. */

/* Small steps in one turn: an entry of a folder or a block of a file. BEFORE is the part of a long line that is
 * shown before the found text. */
enum { STEPS = 16, BEFORE = 100, TEXT_BYTES = ALR_SEARCH_LINE_BYTES + ALR_DECODED_BYTES(ALR_BLOCK_BYTES) };

struct search {
    struct alr_visit *visit; /* NULL: the request waits for one. */
    bool ignore_case;
    bool all_files; /* There is no pattern. */
    size_t wanted_size;
    uint8_t wanted[ALR_MAX_SEARCH_BYTES];
    struct alr_pattern pattern;
    char path[ALR_MAX_FILE_PATH_BYTES];

    struct alr_disk_file file;
    struct alr_decoder decoder;
    bool first_block;
    bool file_ended;
    bool reported;    /* This line has its record. */
    bool start_is_cut; /* The start of this line is not in the memory now. */
    uint32_t line;
    size_t position; /* The start of the line in the text. */
    size_t used;
};

static struct search *searches; /* ALR_MAX_REQUESTS entries. */

bool alr_search_open(void)
{
    searches = alr_start_memory(ALR_MAX_REQUESTS, sizeof *searches);
    return searches != NULL;
}
/* The text of the current file, with the index of the visit. */
static uint8_t texts[ALR_MAX_FOLDER_REQUESTS][TEXT_BYTES];

static uint8_t fold(uint8_t byte)
{
    return byte >= 'A' && byte <= 'Z' ? (uint8_t)(byte + ('a' - 'A')) : byte;
}

/* Reads the text to search for. */
static bool read_wanted(struct alr_request *request, struct search *search, const uint8_t **data, size_t *size)
{
    enum { HEADER_BYTES = 3 };
    if (*size < HEADER_BYTES) {
        return false;
    }
    const uint32_t flags = (*data)[0];
    const size_t length = alr_get_u16(*data + 1);
    if ((flags & ~(uint32_t)ALR_SEARCH_IGNORE_CASE) != 0 || length > *size - HEADER_BYTES) {
        return false;
    }
    const uint8_t *text = *data + HEADER_BYTES;
    if (length == 0 || length > ALR_MAX_SEARCH_BYTES || memchr(text, '\n', length) != NULL) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0,
                           "The text to search for must be a part of one line, with 1 to 1024 bytes.");
        return false;
    }
    search->ignore_case = flags != 0;
    search->wanted_size = length;
    for (size_t i = 0; i < length; i++) {
        search->wanted[i] = search->ignore_case ? fold(text[i]) : text[i];
    }
    *data += HEADER_BYTES + length;
    *size -= HEADER_BYTES + length;
    return true;
}

bool alr_search_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct search *search = &searches[request->slot];
    search->visit = NULL;
    search->file.open = false;
    if (!read_wanted(request, search, &arguments, &size) || size < sizeof(uint16_t)) {
        return false;
    }
    search->all_files = alr_get_u16(arguments) == 0;
    if (search->all_files) {
        arguments += sizeof(uint16_t);
        size -= sizeof(uint16_t);
    } else if (!alr_request_pattern(request, &arguments, &size, &search->pattern)) {
        return false;
    }
    return alr_request_path(request, arguments, size, search->path);
}

static bool equal(const struct search *search, const uint8_t *text)
{
    if (!search->ignore_case) {
        return memcmp(text, search->wanted, search->wanted_size) == 0;
    }
    for (size_t i = 0; i < search->wanted_size; i++) {
        if (fold(text[i]) != search->wanted[i]) {
            return false;
        }
    }
    return true;
}

/* Returns the place of the wanted text, or <size> if it is not there. */
static size_t find_text(const struct search *search, const uint8_t *text, size_t size)
{
    size_t i = 0;
    while (size - i >= search->wanted_size) {
        if (!search->ignore_case) {
            const uint8_t *next = memchr(text + i, search->wanted[0], size - i - search->wanted_size + 1);
            if (next == NULL) {
                return size;
            }
            i = (size_t)(next - text);
        }
        if (equal(search, text + i)) {
            return i;
        }
        i++;
    }
    return size;
}

static bool continues_character(uint8_t byte)
{
    return ((uint32_t)byte & 0xC0U) == 0x80U;
}

/* Adds the record of a line. <place> is the found text. <is_open>: the line has more text after <size>. */
static void report(const struct search *search, const uint8_t *line, size_t size, size_t place, bool is_open)
{
    size_t start = 0;
    size_t end = size;
    if (size > ALR_MAX_FOUND_LINE_BYTES) {
        start = place > BEFORE ? place - BEFORE : 0;
        start = size - start < ALR_MAX_FOUND_LINE_BYTES ? size - ALR_MAX_FOUND_LINE_BYTES : start;
        end = start + ALR_MAX_FOUND_LINE_BYTES;
        while (start < place && continues_character(line[start])) {
            start++;
        }
        while (end < size && end > start && continues_character(line[end])) {
            end--;
        }
    }
    const char *path = search->visit->walk.path;
    const size_t length = strlen(path);
    uint8_t *record = alr_visit_record(search->visit, ALR_SEARCH_HEADER_BYTES + length + (end - start));
    record[0] = (uint8_t)((start > 0 || search->start_is_cut ? ALR_FOUND_CUT_START : 0) +
                          (end < size || is_open ? ALR_FOUND_CUT_END : 0));
    alr_put_u32(record + 1, search->line);
    alr_put_u16(record + 5, (uint16_t)length);
    alr_copy(record + ALR_SEARCH_HEADER_BYTES, path, length);
    alr_copy(record + ALR_SEARCH_HEADER_BYTES + length, line + start, end - start);
}

static void check_line(struct search *search, const uint8_t *line, size_t size, bool is_open)
{
    if (!search->reported) {
        const size_t place = find_text(search, line, size);
        if (place < size) {
            report(search, line, size, place, is_open);
            search->reported = true;
        }
    }
}

/* Searches the lines in the memory. Returns false if the records must go out first. */
static bool check_lines(struct alr_request *request, struct search *search)
{
    const uint8_t *text = texts[search->visit->index];
    while (search->position < search->used && !search->visit->ended) {
        const uint8_t *line = text + search->position;
        const size_t left = search->used - search->position;
        const uint8_t *end = memchr(line, '\n', left);
        const bool is_open = end == NULL && !search->file_ended;
        if (is_open && left <= ALR_SEARCH_LINE_BYTES) {
            return true;
        }
        if (!alr_visit_ready(request, search->visit)) {
            return false;
        }
        size_t size = end == NULL ? left : (size_t)(end - line);
        search->position += end == NULL ? size : size + 1;
        if (size > 0 && !is_open && line[size - 1] == '\r') {
            size--;
        }
        check_line(search, line, size, is_open);
        if (is_open) {
            /* A long line. The wanted text can start in this part and end in the next one. */
            search->position -= search->wanted_size - 1;
            search->start_is_cut = true;
            return true;
        }
        search->line++;
        search->reported = false;
        search->start_is_cut = false;
    }
    return true;
}

static void read_block(struct search *search)
{
    uint8_t block[ALR_BLOCK_BYTES];
    uint8_t *text = texts[search->visit->index];
    size_t size = 0;
    size_t done = 1;
    size_t mark = 0;
    enum alr_disk_status status = ALR_DISK_OK;
    while (status == ALR_DISK_OK && done > 0 && size < sizeof block) {
        status = alr_disk_read(&search->file, block + size, sizeof block - size, &done);
        size += done;
    }
    const bool is_text = !search->first_block || alr_text_encoding(block, size, &mark) != ALR_ENCODING_BYTES ||
                         memchr(block, '\0', size) == NULL;
    if (status != ALR_DISK_OK || !is_text) {
        alr_visit_failed(search->visit, search->visit->walk.path, is_text ? status : ALR_DISK_MISSING);
        alr_disk_close(&search->file);
        return;
    }
    const size_t rest = search->used - search->position;
    alr_move(text, text + search->position, rest);
    search->first_block = false;
    search->file_ended = done == 0;
    search->position = 0;
    search->used = rest + alr_text_decode(&search->decoder, block, size, search->file_ended, text + rest);
}

static void start_file(struct search *search, enum alr_disk_status status)
{
    search->decoder = (struct alr_decoder){0};
    search->first_block = true;
    search->file_ended = false;
    search->reported = false;
    search->start_is_cut = false;
    search->line = 1;
    search->position = 0;
    search->used = 0;
    if (status != ALR_DISK_OK) {
        alr_visit_failed(search->visit, search->visit->walk.path, status);
    }
}

static void next_entry(struct search *search)
{
    struct alr_visit *visit = search->visit;
    struct alr_walk *walk = &visit->walk;
    const enum alr_walk_event event = alr_walk_next(walk);
    if (event == ALR_WALK_END) {
        visit->ended = true;
    } else if (event == ALR_WALK_ERROR) {
        alr_visit_failed(visit, walk->path, walk->status);
    } else if (event == ALR_WALK_ENTRY && walk->entry.kind == ALR_ENTRY_FOLDER) {
        const enum alr_disk_status status = alr_walk_enter(walk);
        if (status != ALR_DISK_OK) {
            alr_visit_failed(visit, walk->path, status);
        }
    } else if (event == ALR_WALK_ENTRY && walk->entry.kind == ALR_ENTRY_FILE &&
               (search->all_files || alr_pattern_matches(&search->pattern, walk->path))) {
        start_file(search, alr_folder_open_file(alr_walk_folder(walk), &search->file));
    }
}

/* The path can be a folder or one file. */
static enum alr_disk_status open_path(struct search *search)
{
    struct alr_walk *walk = &search->visit->walk;
    enum alr_disk_status status = alr_walk_start(walk, search->path);
    if (status != ALR_DISK_NOT_FOLDER) {
        return status;
    }
    status = alr_disk_open(search->path, &search->file);
    if (status == ALR_DISK_OK) {
        /* The records have the last name of the path. */
        const char *name = strrchr(search->path, '/');
        const char *other = alr_folder_windows_names() ? strrchr(search->path, '\\') : NULL;
        name = name == NULL || (other != NULL && other > name) ? other : name;
        name = name == NULL ? search->path : name + 1;
        alr_copy(walk->path, name, strlen(name) + 1);
        start_file(search, status);
    }
    return status;
}

bool alr_search_step(struct alr_request *request)
{
    struct search *search = &searches[request->slot];
    if (search->visit == NULL) {
        search->visit = alr_visit_get(request);
        if (search->visit == NULL) {
            return false;
        }
        const enum alr_disk_status status = open_path(search);
        if (status != ALR_DISK_OK) {
            alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_disk_text(status));
            return true;
        }
    }
    struct alr_visit *visit = search->visit;
    for (int i = 0; i < STEPS && !visit->ended; i++) {
        if (!search->file.open) {
            next_entry(search);
        } else if (!check_lines(request, search)) {
            return i > 0;
        } else if (search->file_ended) {
            alr_disk_close(&search->file);
        } else if (!visit->ended) {
            read_block(search);
        }
    }
    return visit->ended ? alr_visit_finish(request, visit) : true;
}

void alr_search_stop(struct alr_request *request)
{
    struct search *search = &searches[request->slot];
    alr_disk_close(&search->file);
    alr_visit_free(search->visit);
    search->visit = NULL;
}
