#ifndef ALR_FUZZ_WORLD_H
#define ALR_FUZZ_WORLD_H

/* Runs the event loop of a full program in a second thread, and gives it the commands of one input after the other.
 * Only one of the two threads runs at a time.
 *
 * A command: kind (1), number of the connection (1), size of its data (2), data. After it, the program works until it
 * has nothing to do. With 128 added to its kind, a command arrives together with the next one. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Each path in an input starts with FUZZ_INPUT_ROOT. It is replaced by the folder of this process, which has a name
 * of the same length. */
#define FUZZ_INPUT_ROOT "/dev/shm/alr-fuzz-000000"

struct fuzz_command {
    uint8_t kind;
    uint8_t number;
    const uint8_t *data;
    size_t size;
};

struct fuzz_program {
    /* One time, before the program starts. */
    void (*prepare)(const char *root);
    /* Before each input. */
    void (*reset)(const char *root);
    void (*command)(const struct fuzz_command *command);
    /* After each input, when all connections are closed. */
    void (*check)(const char *root);
    /* The program. If it ends, it starts again. */
    void (*run)(const char *root);
};

/* Makes the folder and starts the thread. The thread can write only in this folder: Landlock stops everything else,
 * so no input can damage the PC. If Landlock is missing, the fuzz test does not start. */
void fuzz_open(const struct fuzz_program *program);
/* Runs one input to its end. */
void fuzz_run(const uint8_t *data, size_t size);

void fuzz_time_passes(uint64_t time_ms);

/* Files for prepare and reset. An error ends the fuzz test. */
void fuzz_require(bool correct, const char *text);
void fuzz_path(char *path, size_t size, const char *folder, const char *name);
void fuzz_file(const char *folder, const char *name, const void *data, size_t size);
/* Deletes the file or the folder with everything in it. */
void fuzz_remove(const char *folder, const char *name);

#endif
