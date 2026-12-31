#include <string.h>

#include "access/identity.h"
#include "broker/broker.h"
#include "broker/login.h"
#include "broker/new_password.h"
#include "broker/setup.h"
#include "common/limits.h"
#include "common/program.h"

/* A test can set a shorter time. */
static bool idle_time(uint32_t *seconds)
{
    char text[16];
    *seconds = ALR_BROKER_IDLE_SECONDS;
    return alr_platform_environment("ALR_BROKER_IDLE_SECONDS", text, sizeof text) &&
           (text[0] == '\0' || alr_parse_number(text, 1, ALR_BROKER_IDLE_SECONDS, seconds));
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    char folder[ALR_MAX_PATH_BYTES];
    uint32_t seconds = 0;
    if (!alr_platform_start(argc, argv, &arguments)) {
        return alr_program_error("The program cannot read its arguments.");
    }
    if (alr_program_wants_version(&arguments)) {
        return alr_program_version("alr-broker");
    }
    if (!alr_state_folder(folder, sizeof folder)) {
        return alr_program_error("ALR_STATE_DIR must be a full path.");
    }
    if (!idle_time(&seconds)) {
        return alr_program_error("ALR_BROKER_IDLE_SECONDS must be a number from 1 to 1800.");
    }
    if (arguments.count == 2 && strcmp(arguments.values[1], "run") == 0) {
        return alr_broker_run(folder, seconds);
    }
    if (arguments.count == 2 && strcmp(arguments.values[1], "key") == 0) {
        return alr_identity_print(folder);
    }
    /* "alr connect" uses login-window and login-different. */
    if (arguments.count == 3 && strcmp(arguments.values[1], "login") == 0) {
        return alr_login_run(folder, arguments.values[2], false, false);
    }
    if (arguments.count == 3 && strcmp(arguments.values[1], "login-window") == 0) {
        return alr_login_run(folder, arguments.values[2], true, false);
    }
    if (arguments.count == 3 && strcmp(arguments.values[1], "login-different") == 0) {
        return alr_login_run(folder, arguments.values[2], true, true);
    }
    /* "alr password" uses password-window. */
    if (arguments.count == 3 && strcmp(arguments.values[1], "password") == 0) {
        return alr_new_password_run(arguments.values[2], false);
    }
    if (arguments.count == 3 && strcmp(arguments.values[1], "password-window") == 0) {
        return alr_new_password_run(arguments.values[2], true);
    }
    /* "alr setup" uses setup-window. */
    if (arguments.count > 2 && (strcmp(arguments.values[1], "setup") == 0 ||
                                strcmp(arguments.values[1], "setup-window") == 0)) {
        const struct alr_arguments own = {.count = arguments.count - 2, .values = arguments.values + 2};
        return alr_setup_run(&own, strcmp(arguments.values[1], "setup-window") == 0);
    }
    return alr_program_usage("alr-broker run | key | login <target> | password <target> | setup [<user>@]<host> | --version");
}
