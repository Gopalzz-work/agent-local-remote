#ifndef ALR_CLI_TABLE_H
#define ALR_CLI_TABLE_H

/* Makes the rows of the JSON list from the text table of a Target. The format is in common/system.h. Only the first
 * table counts. A value that is missing, "-", or not a number in a column for numbers becomes null. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct alr_table_column {
    const char *name; /* NULL: the end of the list. */
    bool is_number;
};

/* <list> is the name of the array. Each row gets all columns, in this order. A Target cannot add another name. */
void alr_table_start(const char *list, const struct alr_table_column *columns);
/* The next part of the text, with no control characters except tabs and line ends. */
void alr_table_add(const uint8_t *data, size_t size);
/* The end of the text. It also starts an empty list. */
void alr_table_finish(void);

#endif
