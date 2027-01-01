#ifndef ALR_PLATFORM_PROCESS_H
#define ALR_PLATFORM_PROCESS_H

/* Starts other programs. It knows nothing about requests or packets, so each program and each kind of
 * work (a command, a Job) can use it. Call alr_io_start first. The standard streams of a process are
 * streams of platform/io.h, and alr_io_wait also returns when a process ends. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/io.h"

struct alr_process_options {
    /* The text for a shell. NULL: start a program with <arguments> and no shell. */
    const char *command;
    /* A name or a path. NULL: PowerShell on Windows. bash on Linux, or sh if there is no bash. */
    const char *shell;
    /* The program, then its arguments. NULL is after the last one. */
    const char *const *arguments;
    /* NAME=VALUE, added to the variables of this process. The last one with the same name counts. NULL
     * is after the last one. */
    const char *const *environment;
    /* NULL: the home folder. A relative path starts there too. */
    const char *folder;
    /* Only on Linux: run as root, and not as the person who did the setup. */
    bool root;
    /* The process runs in the account of this program, and not in the one of alr_account_select. Only for
     * a part of the Target Tool, never for a command of an agent. */
    bool own_account;
    /* Starts this program again, with <arguments> after its name, with no shell and no login files. The process opens its
     * input and output with alr_io_open_standard. Only for a part of the Target Tool. It is for a long time, so it uses
     * no folder. Stop it with alr_process_close_io for its input, or with alr_process_kill. */
    bool self;
};

enum alr_process_stream { ALR_PROCESS_STDIN, ALR_PROCESS_STDOUT, ALR_PROCESS_STDERR, ALR_PROCESS_STREAMS };

enum alr_process_state {
    /* The system did not tell yet if the start was possible. */
    ALR_PROCESS_STARTS,
    ALR_PROCESS_RUNS,
    ALR_PROCESS_ENDED,
    /* It did not start. alr_process_error explains it. */
    ALR_PROCESS_FAILED
};

struct alr_process;

/* The options are necessary only during this call. NULL: too many processes run. A start that is not
 * possible gives a process with the state FAILED, at once or later. */
struct alr_process *alr_process_start(const struct alr_process_options *options);

/* NULL if the stream is closed or the process did not start. */
struct alr_io *alr_process_io(const struct alr_process *process, enum alr_process_stream stream);
/* For stdin, the process then reads the end of its input. Flush first. */
void alr_process_close_io(struct alr_process *process, enum alr_process_stream stream);

/* <code> is valid after ENDED. The streams can have more data at that time. */
enum alr_process_state alr_process_state(struct alr_process *process, uint32_t *code);
const char *alr_process_error(const struct alr_process *process);

/* Stops the process and all processes that it started. */
void alr_process_kill(struct alr_process *process);
/* Frees everything. Processes that still run in the background continue. */
void alr_process_close(struct alr_process *process);

/* Starts this program again as a separate process. It continues when this process ends. It gets the
 * arguments, no other open file, and nothing to read. The result is its standard output. NULL: it did
 * not start. The list of the arguments ends with NULL. */
struct alr_io *alr_process_detach(const char *const *arguments);

/* For the new process of alr_process_detach: writes a text to its standard output. False: the process that started it
 * does not read any more. */
bool alr_process_report(const char *text);

/* alr-target calls it first. alr_process_start uses this program a second time. On Windows it is a small
 * process between the Target Tool and the command. On Linux it takes the place of the login shell, and then
 * the command takes its place. True: this is that process, it ended its work, and main must return <code>. */
bool alr_process_launcher(int argc, char *const argv[], int *code);

#endif
