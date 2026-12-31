#include "platform/system.h"

#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Services with systemctl. The program that uses this file has one thread, and each
 * NOLINT(concurrency-mt-unsafe) below has this reason. */

enum { LINE_BYTES = 4096, DECIMAL = 10, NO_PERMISSION = 4 };

#define SUFFIX ".service"
#define PROPERTIES "--property=Id,LoadState,ActiveState,SubState,UnitFileState,MainPID,Description"

/* systemctl while it runs. */
struct reader {
    pid_t process;
    FILE *output;
};

struct names {
    size_t count;
    char values[ALR_MAX_LISTED_SERVICES][ALR_MAX_SYSTEM_TEXT_BYTES];
};

struct unit {
    bool found;
    bool active;
    bool exited;
    struct alr_service_info service;
};

static bool fail(struct alr_system_error *error, const char *text)
{
    /* A text that is too long is cut. */
    (void)snprintf(error->text, sizeof error->text, "%s", text);
    return false;
}

static bool has_systemd(struct alr_system_error *error)
{
    return access("/run/systemd/system", F_OK) == 0 ||
           fail(error, "This Target has no systemd. alr can control services only with systemd.");
}

/* The last element of <arguments> is NULL. With <with_errors>, the errors are a part of the output. */
static bool start_systemctl(struct reader *reader, const char *const *arguments, bool with_errors,
                            struct alr_system_error *error)
{
    int ends[2] = {-1, -1};
    posix_spawn_file_actions_t actions;
    /* The names and words must be in English, and the text in UTF-8. NOLINTNEXTLINE(concurrency-mt-unsafe) */
    if (setenv("LC_ALL", "C.UTF-8", 1) != 0 || pipe(ends) != 0) {
        return fail(error, "The Target has no more resources.");
    }
    int result = posix_spawn_file_actions_init(&actions);
    if (result == 0) {
        result = posix_spawn_file_actions_addclose(&actions, ends[0]) != 0 ||
                         posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO) != 0 ||
                         (with_errors && posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO) != 0) ||
                         posix_spawn_file_actions_addclose(&actions, ends[1]) != 0
                     ? ENOMEM
                     : posix_spawnp(&reader->process, "systemctl", &actions, NULL, (char *const *)arguments,
                                    environ);
        (void)posix_spawn_file_actions_destroy(&actions); /* It only frees memory. */
    }
    (void)close(ends[1]); /* Only the new process writes. */
    reader->output = result == 0 ? fdopen(ends[0], "r") : NULL;
    if (reader->output == NULL) {
        (void)close(ends[0]); /* It was never in use. */
        return fail(error, "The program systemctl cannot be started.");
    }
    return true;
}

/* Returns the exit code of systemctl, or -1. */
static int end_systemctl(struct reader *reader)
{
    int status = 0;
    (void)fclose(reader->output); /* It was only for reading. */
    reader->output = NULL;
    pid_t done = waitpid(reader->process, &status, 0);
    while (done == -1 && errno == EINTR) {
        done = waitpid(reader->process, &status, 0);
    }
    return done == reader->process && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Removes the line end. The rest of a line that is too long is lost. */
static bool read_line(FILE *file, char *line, size_t size)
{
    if (fgets(line, (int)size, file) == NULL) {
        return false;
    }
    const size_t length = strcspn(line, "\n");
    if (length < size && line[length] == '\0') {
        int character = fgetc(file);
        for (size_t i = 0; character != EOF && character != '\n'; i++) {
            if (i == ALR_MAX_SERVICE_LINE_BYTES) {
                return false; /* The end of the pipe then stops systemctl, and end_systemctl reports an error. */
            }
            character = fgetc(file);
        }
    }
    line[length < size ? length : 0] = '\0';
    return true;
}

/* The words of systemd in the words of alr. */

static const char *start_of(const char *file_state)
{
    if (strncmp(file_state, "enabled", strlen("enabled")) == 0) {
        return "automatic";
    }
    if (file_state[0] == '\0') {
        return "-";
    }
    /* A disabled unit of systemd can start by hand. A masked one cannot start. */
    return strncmp(file_state, "masked", strlen("masked")) == 0 ? "disabled" : "manual";
}

static void set_state(struct unit *unit, const char *state)
{
    unit->active = strcmp(state, "active") == 0 || strcmp(state, "reloading") == 0 ||
                   strcmp(state, "refreshing") == 0;
    if (strcmp(state, "activating") == 0) {
        unit->service.state = "starting";
    } else if (strcmp(state, "deactivating") == 0) {
        unit->service.state = "stopping";
    } else if (strcmp(state, "failed") == 0) {
        unit->service.state = "failed";
    } else {
        unit->service.state = "stopped";
    }
}

/* The suffix is always the same, and Windows has none. */
static void set_name(char *to, size_t size, const char *unit)
{
    const size_t length = strlen(unit);
    const size_t suffix = strlen(SUFFIX);
    const bool has = length > suffix && strcmp(unit + length - suffix, SUFFIX) == 0;
    /* A name of systemd has less than 256 characters. */
    (void)snprintf(to, size, "%.*s", (int)(has ? length - suffix : length), unit);
}

static void set_property(struct unit *unit, char *line)
{
    char *value = strchr(line, '=');
    struct alr_service_info *service = &unit->service;
    if (value == NULL) {
        return;
    }
    *value = '\0';
    value++;
    if (strcmp(line, "Id") == 0) {
        set_name(service->name, sizeof service->name, value);
    } else if (strcmp(line, "LoadState") == 0) {
        unit->found = strcmp(value, "not-found") != 0;
    } else if (strcmp(line, "ActiveState") == 0) {
        set_state(unit, value);
    } else if (strcmp(line, "SubState") == 0) {
        unit->exited = strcmp(value, "exited") == 0;
    } else if (strcmp(line, "UnitFileState") == 0) {
        service->start = start_of(value);
    } else if (strcmp(line, "MainPID") == 0) {
        service->process = strtoull(value, NULL, DECIMAL);
    } else if (strcmp(line, "Description") == 0) {
        /* A text that is too long is cut. */
        (void)snprintf(service->title, sizeof service->title, "%s", value);
    }
}

/* Reads the lines of one unit. An empty line is after each one. */
static bool read_unit(FILE *file, struct unit *unit)
{
    char line[LINE_BYTES];
    bool any = false;
    *unit = (struct unit){.service = {.state = "stopped", .start = "-"}};
    while (read_line(file, line, sizeof line) && (line[0] != '\0' || !any)) {
        any = any || line[0] != '\0';
        set_property(unit, line);
    }
    if (unit->active) {
        unit->service.state = unit->exited ? "finished" : "running";
    }
    return any;
}

/* The list. The files on the disk give the names of the stopped services, which are not in the memory of
 * systemd. systemd then gives the data of these and of all services in its memory. */

static bool known(const struct names *names, const char *name)
{
    for (size_t i = 0; i < names->count; i++) {
        if (strcmp(names->values[i], name) == 0) {
            return true;
        }
    }
    return false;
}

static void remember(struct names *names, const char *name)
{
    if (names->count < ALR_MAX_LISTED_SERVICES) {
        /* A name of systemd always fits. */
        (void)snprintf(names->values[names->count], sizeof names->values[0], "%s", name);
        names->count++;
    }
}

/* A line is "<name>.service <state> <default>". "<name>@.service" is a template and not a service. */
static bool read_files(struct names *names, struct alr_system_error *error)
{
    static const char *const arguments[] = {"systemctl",   "list-unit-files", "--type=service", "--plain",
                                            "--no-legend", "--no-pager",      NULL};
    struct reader reader = {0};
    char line[ALR_MAX_SYSTEM_TEXT_BYTES];
    names->count = 0;
    if (!start_systemctl(&reader, arguments, false, error)) {
        return false;
    }
    while (read_line(reader.output, line, sizeof line)) {
        line[strcspn(line, " ")] = '\0';
        if (line[0] != '\0' && strstr(line, "@.") == NULL) {
            remember(names, line);
        }
    }
    return end_systemctl(&reader) == 0 || fail(error, "systemctl cannot list the files of the services.");
}

static bool start_list(struct reader *reader, struct alr_system_error *error)
{
    static struct names files;
    static const char *arguments[ALR_MAX_LISTED_SERVICES + 6] = {"systemctl", "show", PROPERTIES, "--",
                                                                 "*.service"};
    size_t count = 5;
    if (!has_systemd(error) || !read_files(&files, error)) {
        return false;
    }
    for (size_t i = 0; i < files.count; i++) {
        arguments[count] = files.values[i];
        count++;
    }
    arguments[count] = NULL;
    return start_systemctl(reader, arguments, false, error);
}

bool alr_system_next_service(struct alr_service_info *service, struct alr_system_error *error)
{
    static struct names names;
    static struct reader reader;
    static struct unit unit;
    if (reader.output == NULL && !start_list(&reader, error)) {
        return false;
    }
    while (read_unit(reader.output, &unit)) {
        /* A service can have more than one name, and it can be in both parts of the list. */
        if (unit.found && !known(&names, unit.service.name)) {
            *service = unit.service;
            remember(&names, service->name);
            return true;
        }
    }
    names.count = 0;
    if (end_systemctl(&reader) != 0) {
        return fail(error, "systemctl cannot read the services.");
    }
    return false;
}

/* The change of one service. */

/* systemctl reads the characters * ? [ as a pattern for many services, and other characters are never in
 * a name. */
static bool unit_name(const char *name, char *unit, size_t size)
{
    const size_t length = strlen(name);
    const size_t suffix = strlen(SUFFIX);
    const bool has = length > suffix && strcmp(name + length - suffix, SUFFIX) == 0;
    const int written = snprintf(unit, size, "%s%s", name, has ? "" : SUFFIX);
    static const char allowed[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789:-_.\\@";
    return length > 0 && name[0] != '-' && name[strspn(name, allowed)] == '\0' && written > 0 &&
           (size_t)written < size;
}

static bool show_unit(const char *name, struct unit *unit, struct alr_system_error *error)
{
    struct reader reader = {0};
    const char *const arguments[] = {"systemctl", "show", PROPERTIES, "--", name, NULL};
    if (!start_systemctl(&reader, arguments, false, error)) {
        return false;
    }
    const bool read = read_unit(reader.output, unit);
    return (end_systemctl(&reader) == 0 && read) || fail(error, "systemctl cannot read the service.");
}

static bool change_unit(const char *word, const char *name, const char *unit, struct alr_system_error *error)
{
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    struct reader reader = {0};
    const char *const arguments[] = {"systemctl", "--no-ask-password", word, "--", unit, NULL};
    if (!start_systemctl(&reader, arguments, true, error)) {
        return false;
    }
    size_t size = 0;
    /* Reads also what does not fit, so that systemctl never waits. */
    for (int character = fgetc(reader.output); character != EOF; character = fgetc(reader.output)) {
        if (size < sizeof text - 1) {
            text[size] = (char)character;
            size++;
        }
    }
    text[size] = '\0';
    const int code = end_systemctl(&reader);
    if (code == 0) {
        return true;
    }
    if (code == NO_PERMISSION || strstr(text, "authentication") != NULL || strstr(text, "Access denied") != NULL) {
        /* A name that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "The permission to %s the service %s is missing.", word,
                       name);
        return false;
    }
    text[size == 0 || text[size - 1] != '\n' ? size : size - 1] = '\0';
    return fail(error, size == 0 ? "systemctl failed and gave no reason." : text);
}

bool alr_system_change_service(enum alr_service_action action, const char *name, uint32_t protected_process,
                               struct alr_service_info *service, struct alr_system_error *error)
{
    static struct unit unit;
    char full_name[ALR_MAX_SERVICE_NAME_BYTES + sizeof SUFFIX];
    const char *word = action == ALR_SERVICE_START ? "start" : action == ALR_SERVICE_STOP ? "stop" : "restart";
    assert(protected_process > 0);
    if (!has_systemd(error)) {
        return false;
    }
    if (!unit_name(name, full_name, sizeof full_name)) {
        return fail(error, "The name of the service is not correct.");
    }
    if (!show_unit(full_name, &unit, error)) {
        return false;
    }
    if (!unit.found) {
        /* A name that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "There is no service with the name %s.", name);
        return false;
    }
    if (action != ALR_SERVICE_START && unit.service.process == protected_process) {
        return fail(error, "This service is the Target Tool. Without it, alr has no access to the Target.");
    }
    if (!change_unit(word, name, full_name, error) || !show_unit(full_name, &unit, error)) {
        return false;
    }
    *service = unit.service;
    return true;
}
