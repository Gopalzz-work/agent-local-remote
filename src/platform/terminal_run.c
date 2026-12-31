#include "platform/terminal_run.h"

#include <assert.h>
#include <string.h>

/* A line end stays in the text until the next line starts, so that the last line is never lost. */
void alr_terminal_keep_line(const struct alr_terminal_run *run, const char *part, size_t size)
{
    assert(run != NULL && run->last_error_size > 0 && part != NULL);
    size_t used = strlen(run->last_error);
    for (size_t i = 0; i < size; i++) {
        if (part[i] == '\r' || part[i] == '\n') {
            if (used > 0 && run->last_error[used - 1] != '\n' && used < run->last_error_size - 1) {
                run->last_error[used] = '\n';
                used++;
            }
            continue;
        }
        if (used > 0 && run->last_error[used - 1] == '\n') {
            used = 0;
        }
        /* An agent reads this line, so it has only printable ASCII. One byte stays free for the line end. */
        if (used < run->last_error_size - 2) {
            run->last_error[used] = '?';
            if (part[i] >= ' ' && part[i] <= '~') {
                run->last_error[used] = part[i];
            }
            used++;
        }
    }
    run->last_error[used] = '\0';
}
