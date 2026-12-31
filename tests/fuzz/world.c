#include "world.h"

#include <fcntl.h>
#include <fts.h>
#include <linux/landlock.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "common/bytes.h"
#include "network.h"

enum { INPUT_BYTES = 65536, PATH_BYTES = 256, HEADER_BYTES = 4, KIND_MASK = 127, ROOT_CHARS = sizeof FUZZ_INPUT_ROOT - 1 };
/* A version of Landlock that also controls a change of the size of a file. */
enum { LANDLOCK_VERSION = 3, LAST_RIGHT = 14 };
/* After the end of an input, the program gets this number of turns to close everything. */
enum { LAST_TURNS = 400 };

static const struct fuzz_program *program;
static char root[] = "/dev/shm/alr-fuzz-XXXXXX";
static sem_t start_input;
static sem_t input_ended;
static uint8_t input[INPUT_BYTES];
static size_t input_size;
static size_t input_at;
static int last_turns;
static uint64_t now_ms = 1000;
static pid_t owner;

_Static_assert(sizeof root == sizeof FUZZ_INPUT_ROOT, "The names must have the same length.");

void fuzz_require(bool correct, const char *text)
{
    if (!correct) {
        (void)fprintf(stderr, "fuzz test: %s\n", text);
        abort();
    }
}

void fuzz_path(char *path, size_t size, const char *folder, const char *name)
{
    const int length = snprintf(path, size, "%s/%s", folder, name);
    fuzz_require(length > 0 && (size_t)length < size, "A path is too long.");
}

void fuzz_file(const char *folder, const char *name, const void *data, size_t size)
{
    char path[PATH_BYTES];
    fuzz_path(path, sizeof path, folder, name);
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    fuzz_require(file >= 0 && write(file, data, size) == (ssize_t)size && close(file) == 0, "A file cannot be written.");
}

static void remove_tree(const char *path)
{
    char start[PATH_BYTES];
    char *paths[] = {start, NULL};
    fuzz_require(strncmp(path, root, ROOT_CHARS) == 0 && strlen(path) < sizeof start, "This folder must stay.");
    alr_copy(start, path, strlen(path) + 1);
    /* FTS_PHYSICAL never follows a link. */
    FTS *tree = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
    fuzz_require(tree != NULL, "A folder cannot be read.");
    for (const FTSENT *entry = fts_read(tree); entry != NULL; entry = fts_read(tree)) {
        if (entry->fts_info == FTS_D) {
            (void)chmod(entry->fts_path, S_IRWXU); /* An input can remove the rights. */
        } else {
            (void)remove(entry->fts_path); /* The next input finds what stays. */
        }
    }
    (void)fts_close(tree);
}

void fuzz_remove(const char *folder, const char *name)
{
    char path[PATH_BYTES];
    fuzz_path(path, sizeof path, folder, name);
    remove_tree(path);
}

static void remove_root(void)
{
    if (getpid() == owner) {
        remove_tree(root);
    }
}

static bool permit(long rules, const char *path, uint64_t rights)
{
    struct landlock_path_beneath_attr rule = {.allowed_access = rights};
    rule.parent_fd = open(path, O_PATH | O_CLOEXEC);
    const bool added = rule.parent_fd >= 0 &&
                       syscall(SYS_landlock_add_rule, rules, LANDLOCK_RULE_PATH_BENEATH, &rule, 0) == 0;
    return rule.parent_fd >= 0 && close(rule.parent_fd) == 0 && added;
}

/* The symbols for the report of a defect are in the program. */
static bool permit_program(long rules, uint64_t rights)
{
    char path[PATH_BYTES * 4];
    const ssize_t length = readlink("/proc/self/exe", path, sizeof path - 1);
    if (length <= 0) {
        return false;
    }
    path[length] = '\0';
    return permit(rules, path, rights & ~(uint64_t)LANDLOCK_ACCESS_FS_READ_DIR);
}

/* From now on, this thread can write only in <root>. */
static void close_the_door(void)
{
    const uint64_t all = (UINT64_C(1) << (LAST_RIGHT + 1)) - 1;
    const uint64_t reads = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_EXECUTE;
    const struct landlock_ruleset_attr attributes = {.handled_access_fs = all};
    const long version = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    fuzz_require(version >= LANDLOCK_VERSION, "This kernel has no Landlock, so an input could damage the PC.");
    const long rules = syscall(SYS_landlock_create_ruleset, &attributes, sizeof attributes, 0);
    /* The sanitizers start llvm-symbolizer for a report. */
    fuzz_require(rules >= 0 && permit(rules, root, all) && permit(rules, "/usr", reads) && permit(rules, "/proc", reads) &&
                     permit_program(rules, reads) &&
                     prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && syscall(SYS_landlock_restrict_self, rules, 0) == 0,
                 "Landlock does not work.");
    (void)close((int)rules);
    char path[PATH_BYTES];
    const int length = snprintf(path, sizeof path, "%s-outside", root);
    fuzz_require(length > 0 && mkdir(path, S_IRWXU) != 0 && open("/etc/passwd", O_RDONLY | O_CLOEXEC) < 0,
                 "Landlock did not stop an access outside the folder.");
}

/* The next command of the input. Returns false at the end of the input. */
static bool next_command(bool *together)
{
    if (input_size - input_at < HEADER_BYTES) {
        return false;
    }
    const uint8_t *at = input + input_at;
    const size_t left = input_size - input_at - HEADER_BYTES;
    const size_t size = alr_get_u16(at + 2);
    const struct fuzz_command command = {
        .kind = (uint8_t)(at[0] & (uint32_t)KIND_MASK), .number = at[1], .data = at + HEADER_BYTES, .size = size < left ? size : left};
    *together = at[0] > KIND_MASK;
    input_at += HEADER_BYTES + command.size;
    program->command(&command);
    return true;
}

static void begin_input(void)
{
    while (sem_wait(&start_input) != 0) {
    }
    program->reset(root);
    fuzz_network_closes(false);
    last_turns = 0;
}

void fuzz_idle(uint32_t time_ms)
{
    bool together = true;
    bool found = false;
    while (together && next_command(&together)) {
        found = true;
    }
    if (found) {
        return;
    }
    fuzz_network_closes(true);
    if (fuzz_end_connections() > 0) {
        last_turns++;
        fuzz_require(last_turns < LAST_TURNS, "A connection did not end.");
        now_ms += time_ms;
        return;
    }
    program->check(root);
    /* Each time limit and each delay of this input ends before the next one: 3 days. */
    now_ms += UINT64_C(3) * 86400 * 1000;
    (void)sem_post(&input_ended); /* It cannot fail, because the value is never more than 1. */
    begin_input();
}

void fuzz_time_passes(uint64_t time_ms)
{
    now_ms += time_ms;
}

/* The linker puts it in the place of alr_platform_now_ms (-Wl,--wrap). */
uint64_t __wrap_alr_platform_now_ms(void);
uint64_t __wrap_alr_platform_now_ms(void)
{
    return now_ms;
}

static void *work(void *unused)
{
    (void)unused;
    close_the_door();
    program->prepare(root);
    begin_input();
    for (;;) {
        program->run(root);
    }
    return NULL;
}

void fuzz_open(const struct fuzz_program *new_program)
{
    pthread_t thread = 0;
    program = new_program;
    owner = getpid();
    fuzz_require(mkdtemp(root) != NULL && atexit(remove_root) == 0, "The folder cannot be made.");
    fuzz_require(sem_init(&start_input, 0, 0) == 0 && sem_init(&input_ended, 0, 0) == 0 &&
                     pthread_create(&thread, NULL, work, NULL) == 0 && pthread_detach(thread) == 0,
                 "The thread cannot start.");
}

void fuzz_run(const uint8_t *data, size_t size)
{
    input_size = size < sizeof input ? size : sizeof input;
    input_at = 0;
    alr_copy(input, data, input_size);
    for (size_t i = 0; i + ROOT_CHARS <= input_size; i++) {
        if (memcmp(input + i, FUZZ_INPUT_ROOT, ROOT_CHARS) == 0) {
            alr_copy(input + i, root, ROOT_CHARS);
        }
    }
    (void)sem_post(&start_input); /* It cannot fail, because the value is never more than 1. */
    while (sem_wait(&input_ended) != 0) {
    }
}
