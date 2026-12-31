#include "common/release.h"

/* The programs with another version. They use this file in place of common/release_version.c. */

const char *alr_release(void)
{
    return ALR_TEST_VERSION;
}

const char *alr_release_oldest_controller(void)
{
    return ALR_TEST_OLDEST_CONTROLLER;
}
