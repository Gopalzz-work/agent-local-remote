#include "common/program.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/limits.h"
#include "common/version.h"
#include "platform/files.h"

int alr_program_version(const char *name)
{
    assert(name != NULL);
    /* The flush finds a write error, for example a full disk. */
    if (printf("%s %s\n", name, ALR_VERSION) < 0 || fflush(stdout) != 0) {
        return ALR_EXIT_ERROR;
    }
    return EXIT_SUCCESS;
}

int alr_program_usage(const char *text)
{
    /* The exit code reports the error, also when stderr is closed. */
    (void)fprintf(stderr, "usage: %s\n", text);
    return ALR_EXIT_ERROR;
}

int alr_program_error(const char *text)
{
    /* The exit code reports the error, also when stderr is closed. */
    (void)fprintf(stderr, "error: %s\n", text);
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
