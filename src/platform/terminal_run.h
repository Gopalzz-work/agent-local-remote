#ifndef ALR_PLATFORM_TERMINAL_RUN_H
#define ALR_PLATFORM_TERMINAL_RUN_H

/* Runs another program, for example ssh, in the terminal of this process. The person sees its output and
 * answers its questions there. This process never gets the answers. */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* True if a folder of PATH has the program. */
bool alr_terminal_finds(const char *program);

struct alr_terminal_run {
    /* The name of a program in PATH, then its arguments. NULL is after the last one. No argument can have a
     * double quote, or a backslash at its end. */
    const char *const *arguments;
    /* The program reads this open file from its start. NULL: it reads from the terminal. */
    FILE *input;
    /* The program writes its standard output to this open file. NULL: it writes to the terminal. */
    FILE *output;
    /* Gets the last line that the program wrote to stderr, or "". The terminal shows all lines. */
    char *last_error;
    size_t last_error_size;
};

/* Waits for the end of the program. If this process ends first, the program ends too. Returns false if the
 * program did not start. */
bool alr_terminal_run(const struct alr_terminal_run *run, int *code);

/* Adds a part of stderr to the last line. For the two files that implement alr_terminal_run. */
void alr_terminal_keep_line(const struct alr_terminal_run *run, const char *part, size_t size);

#endif
