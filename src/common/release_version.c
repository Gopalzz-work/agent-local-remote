#include "common/limits.h"
#include "common/release.h"
#include "common/version.h"

/* Only the version is in this file. So a test program can have another version: it links its own copy of these
 * two functions. See tests/other_version.c. */

_Static_assert(sizeof ALR_VERSION <= ALR_MAX_VERSION_BYTES, "The version is too long for HELLO.");

const char *alr_release(void)
{
    return ALR_VERSION;
}

const char *alr_release_oldest_controller(void)
{
    return ALR_OLDEST_CONTROLLER;
}
