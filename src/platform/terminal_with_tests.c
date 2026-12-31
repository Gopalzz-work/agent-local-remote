#include "platform/terminal.h"

#include <string.h>

#include "platform/platform.h"

/* Only a build with ALR_TEST_INPUT has this file. */
bool alr_terminal_is_test(void)
{
    char text[4];
    return alr_platform_environment("ALR_TEST_PASSWORD_INPUT", text, sizeof text) && strcmp(text, "1") == 0;
}
