#include "common/program.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/limits.h"
#include "common/release.h"
#include "common/safe_text.h"
#include "platform/files.h"

enum { HELD_BYTES = 4096 };

static struct {
    bool active;
    size_t used;
    char text[HELD_BYTES];
} held;

static void report(const char *kind, const char *text)
{
    if (!held.active) {
        (void)fprintf(stderr, "%s: %s\n", kind, text); /* The exit code reports the error too. */
        return;
    }
    const size_t space = sizeof held.text - held.used;
    const int length = snprintf(held.text + held.used, space, "%s: %s\n", kind, text);
    if (length > 0) {
        held.used += (size_t)length < space ? (size_t)length : space - 1; /* The end of a long text is lost. */
    }
}

void alr_program_hold_errors(void)
{
    held.active = true;
}

const char *alr_program_held_errors(void)
{
    return held.text;
}

int alr_program_version(const char *name)
{
    assert(name != NULL);
    /* The flush finds a write error, for example a full disk. */
    if (printf("%s %s\n", name, alr_release()) < 0 || fflush(stdout) != 0) {
        return ALR_EXIT_ERROR;
    }
    return EXIT_SUCCESS;
}

int alr_program_usage(const char *text)
{
    report("usage", text);
    return ALR_EXIT_ERROR;
}

int alr_program_error(const char *text)
{
    /* The text can have a part from a Target. A usage text never has one. */
    char safe[HELD_BYTES];
    (void)snprintf(safe, sizeof safe, "%s", text); /* The end of a long text is lost. */
    alr_safe_text(safe, ALR_SAFE_SENTENCE);
    report("error", safe);
    return ALR_EXIT_ERROR;
}

bool alr_program_wants_version(const struct alr_arguments *arguments)
{
    return arguments->count == 2 && strcmp(arguments->values[1], "--version") == 0;
}

bool alr_state_folder(char *path, size_t size)
{
    if (!alr_platform_environment("ALR_STATE_DIR", path, size)) {
        return false;
    }
    /* The Broker has another current folder, so a relative path would be a different one there. */
    return path[0] == '\0' ? alr_platform_user_folder(path, size) : alr_path_absolute(path);
}

bool alr_parse_number(const char *text, uint32_t minimum, uint32_t maximum, uint32_t *number)
{
    if (text[0] < '0' || text[0] > '9') {
        return false;
    }
    char *end = NULL;
    errno = 0;
    const unsigned long long value = strtoull(text, &end, 10);
    if (errno != 0 || *end != '\0' || value < minimum || value > maximum) {
        return false;
    }
    *number = (uint32_t)value;
    return true;
}
