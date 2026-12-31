#include "common/program.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/version.h"
#include "platform/platform.h"

enum { EXIT_USAGE = 2 };

static int print_version(const char *name)
{
    /* The flush finds a write error, for example a full disk. */
    if (printf("%s %s\n", name, ALR_VERSION) < 0 || fflush(stdout) != 0) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int alr_program_run(const char *name, int argc, char *const argv[])
{
    assert(name != NULL);
    assert(argv != NULL);

    if (!alr_platform_start()) {
        return EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        return print_version(name);
    }
    /* The exit code reports the error, also when stderr is closed. */
    (void)fprintf(stderr, "usage: %s --version\n", name);
    return EXIT_USAGE;
}
