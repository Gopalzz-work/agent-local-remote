#include "platform/successor.h"

#include <string.h>

const char *alr_successor_line(struct alr_successor *successor)
{
    if (successor->has_line) {
        return successor->line;
    }
    const size_t space = sizeof successor->line - 1 - successor->used;
    if (space > 0) {
        successor->used += alr_successor_read(successor, successor->line + successor->used, space);
        successor->line[successor->used] = '\0';
    }
    char *end = strchr(successor->line, '\n');
    if (end == NULL) {
        return NULL;
    }
    *end = '\0';
    successor->has_line = true;
    return successor->line;
}
