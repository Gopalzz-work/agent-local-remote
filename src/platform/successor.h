#ifndef ALR_PLATFORM_SUCCESSOR_H
#define ALR_PLATFORM_SUCCESSOR_H

/* A second Target Tool that this one starts, for an update. It gets the account, the variables and the stderr
 * of this process, and it ends when this process ends. The Jobs that it starts do not end with it. In contrast
 * to platform/process.h, no event loop is necessary. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ALR_SUCCESSOR_LINE_BYTES = 128 };

/* For alr_successor_ended: no time limit. */
#define ALR_SUCCESSOR_FOREVER UINT32_MAX

struct alr_successor {
    void *process;
    void *group;
    void *output;
    int64_t id;
    int descriptor;
    bool running;
    bool has_line;
    size_t used;
    char line[ALR_SUCCESSOR_LINE_BYTES];
};

/* The list of the arguments ends with NULL and does not have the program. */
bool alr_successor_start(struct alr_successor *successor, const char *program, const char *const *arguments);
/* The first line of its standard output, without the line end. NULL if it is not here. It never waits. The
 * line stays valid after the end of the process. */
const char *alr_successor_line(struct alr_successor *successor);
/* Waits <wait_ms> at most. True: it ended. */
bool alr_successor_ended(struct alr_successor *successor, uint32_t wait_ms, uint32_t *code);
/* Ends the process and waits until it is gone. One that ended is correct too. */
void alr_successor_stop(struct alr_successor *successor);

/* Only for successor.c: the bytes that are here now. */
size_t alr_successor_read(struct alr_successor *successor, char *data, size_t size);

#endif
