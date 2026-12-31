#include "cli/table.h"

#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "cli/output.h"
#include "common/limits.h"

enum { MAX_COLUMNS = 8, MAX_FIELDS = 32, DECIMAL = 10, NO_FIELD = MAX_FIELDS };

static struct {
    const char *list;
    const struct alr_table_column *columns;
    bool has_head;
    bool ended;
    size_t places[MAX_COLUMNS]; /* The field of each column in a line, or NO_FIELD. */
    size_t used;
    char line[ALR_BLOCK_BYTES]; /* The rest of a longer line is lost. No correct Target sends one. */
} table;

void alr_table_start(const char *list, const struct alr_table_column *columns)
{
    assert(list != NULL && columns != NULL);
    table.list = list;
    table.columns = columns;
    table.has_head = false;
    table.ended = false;
    table.used = 0;
}

/* Cuts the line into its fields. Returns their number. */
static size_t split(const char *fields[MAX_FIELDS])
{
    size_t count = 1;
    fields[0] = table.line;
    for (size_t i = 0; i < table.used && count < MAX_FIELDS; i++) {
        if (table.line[i] == '\t') {
            table.line[i] = '\0';
            fields[count] = table.line + i + 1;
            count++;
        }
    }
    return count;
}

static void read_head(const char *const fields[MAX_FIELDS], size_t count)
{
    for (size_t i = 0; table.columns[i].name != NULL; i++) {
        assert(i < MAX_COLUMNS);
        size_t field = 0;
        while (field < count && strcmp(fields[field], table.columns[i].name) != 0) {
            field++;
        }
        table.places[i] = field < count ? field : NO_FIELD;
    }
}

static void put_number(const char *name, const char *text)
{
    char *end = NULL;
    errno = 0;
    const unsigned long long number = strtoull(text, &end, DECIMAL);
    /* strtoull also accepts a sign and spaces. */
    if (text[0] >= '0' && text[0] <= '9' && *end == '\0' && errno == 0) {
        alr_output_row_number(name, number);
    } else {
        alr_output_row_null(name);
    }
}

static void put_row(const char *const fields[MAX_FIELDS], size_t count)
{
    alr_output_list(table.list);
    alr_output_row();
    for (size_t i = 0; table.columns[i].name != NULL; i++) {
        const struct alr_table_column *column = &table.columns[i];
        const char *text = table.places[i] < count ? fields[table.places[i]] : "-";
        if (column->is_number) {
            put_number(column->name, text);
        } else if (strcmp(text, "-") == 0) {
            alr_output_row_null(column->name);
        } else {
            alr_output_row_text(column->name, (const uint8_t *)text, strlen(text));
        }
    }
}

static void end_line(void)
{
    const char *fields[MAX_FIELDS];
    table.line[table.used] = '\0';
    if (table.used == 0) {
        table.ended = true; /* Another table follows. */
        return;
    }
    const size_t count = split(fields);
    if (table.has_head) {
        put_row(fields, count);
    } else {
        read_head(fields, count);
        table.has_head = true;
    }
    table.used = 0;
}

void alr_table_add(const uint8_t *data, size_t size)
{
    assert(table.columns != NULL);
    for (size_t i = 0; i < size && !table.ended; i++) {
        if (data[i] == '\n') {
            end_line();
        } else if (table.used < sizeof table.line - 1) {
            table.line[table.used] = (char)data[i];
            table.used++;
        }
    }
}

void alr_table_finish(void)
{
    if (table.used > 0 && !table.ended) {
        end_line();
    }
    alr_output_list(table.list);
}
