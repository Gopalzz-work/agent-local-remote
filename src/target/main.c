#include <string.h>

#include "access/identity.h"
#include "common/limits.h"
#include "common/program.h"
#include "platform/account.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/service.h"
#include "target/check.h"
#include "target/files.h"
#include "target/holder.h"
#include "target/server.h"
#include "target/set_password.h"
#include "target/system_helper.h"

static const char usage[] = "alr-target run [--state <folder>] [--address <ip>] [--port <number>] [--account <account>]\n"
                            "       alr-target password [--state <folder>]\n"
                            "       alr-target check [--state <folder>] [--address <ip>] [--port <number>]\n"
                            "       alr-target key [--state <folder>]\n"
                            "       alr-target --version\n"
                            "Without --state, it uses the state folder of the installed Target Tool.";

/* The options that need a call. NULL: all of them are correct. */
static const char *apply_options(struct alr_server_options *options)
{
    static char installed[ALR_MAX_PATH_BYTES];
    if (options->folder == NULL) {
        if (!alr_files_installed(installed, sizeof installed)) {
            return "The path of the state folder is too long.";
        }
        options->folder = installed;
    }
    return options->account == NULL || alr_account_select(options->account) ? NULL : "The account is not correct.";
}

/* Only the service manager of Windows starts it. It has no terminal, so its errors go to a file. */
static int run_service(const struct alr_server_options *options)
{
    char path[ALR_MAX_PATH_BYTES];
    if (!alr_service_open()) {
        return alr_program_error("Only the service manager can start the service. Use alr-target run.");
    }
    if (alr_path_join(options->folder, "service.log", path, sizeof path)) {
        (void)alr_platform_errors_to_file(path); /* Without the file, the service still works. */
    }
    const int code = alr_server_run(options);
    alr_service_failed();
    return code;
}

/* Each option has one value. target/update_run.c gives each option to a new version. */
static bool read_options(const struct alr_arguments *arguments, struct alr_server_options *options)
{
    /* All IPv4 addresses of this PC. The server refuses each PC outside the local network. */
    *options = (struct alr_server_options){.address = "0.0.0.0", .port = (uint16_t)ALR_DEFAULT_PORT};
    for (int i = 2; i + 1 < arguments->count; i += 2) {
        const char *name = arguments->values[i];
        const char *value = arguments->values[i + 1];
        uint32_t number = 0;
        if (strcmp(name, "--state") == 0) {
            options->folder = value;
        } else if (strcmp(name, "--address") == 0) {
            options->address = value;
        } else if (strcmp(name, "--account") == 0) {
            options->account = value;
        } else if (strcmp(name, "--parent") == 0 && alr_parse_number(value, 1, UINT32_MAX, &options->parent)) {
            continue; /* Only an older version uses it. See target/update_run.h. */
        } else if (strcmp(name, "--port") == 0 && alr_parse_number(value, 0, UINT16_MAX, &number)) {
            options->port = (uint16_t)number;
        } else {
            return false;
        }
    }
    return arguments->count % 2 == 0;
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    struct alr_server_options options;
    int code = 0;
    if (alr_process_launcher(argc, argv, &code)) {
        return code;
    }
    if (!alr_platform_start(argc, argv, &arguments)) {
        return alr_program_error("The program cannot read its arguments.");
    }
    if (alr_program_wants_version(&arguments)) {
        return alr_program_version("alr-target");
    }
    if (arguments.count >= 2 && strcmp(arguments.values[1], ALR_HELPER_WORD) == 0) {
        return alr_system_helper(&arguments);
    }
    /* Only for the Target Tool itself. See target/files.h. */
    if (arguments.count == 2 && strcmp(arguments.values[1], "files") == 0) {
        return alr_file_process_run();
    }
    /* Only for the Target Tool itself. See target/holder.h. */
    if (arguments.count == 3 && strcmp(arguments.values[1], "hold") == 0) {
        return alr_holder_run(arguments.values[2]);
    }
    if (arguments.count < 2 || !read_options(&arguments, &options)) {
        return alr_program_usage(usage);
    }
    const char *problem = apply_options(&options);
    if (problem != NULL) {
        return alr_program_error(problem);
    }
    if (strcmp(arguments.values[1], "run") == 0) {
        return alr_server_run(&options);
    }
    if (strcmp(arguments.values[1], "service") == 0) {
        return run_service(&options);
    }
    if (strcmp(arguments.values[1], "password") == 0) {
        return alr_set_password(options.folder);
    }
    if (strcmp(arguments.values[1], "check") == 0) {
        return alr_check(&options);
    }
    if (strcmp(arguments.values[1], "key") == 0) {
        return alr_identity_print(options.folder);
    }
    return alr_program_usage(usage);
}
