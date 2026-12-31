#include <string.h>

#include "access/identity.h"
#include "common/limits.h"
#include "common/program.h"
#include "platform/io.h"
#include "platform/process.h"
#include "target/holder.h"
#include "target/server.h"
#include "target/set_password.h"

static const char usage[] = "alr-target run --state <folder> [--address <ip>] [--port <number>]\n"
                            "       alr-target password --state <folder>\n"
                            "       alr-target key --state <folder>\n"
                            "       alr-target --version";

/* Each option has one value. */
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
        } else if (strcmp(name, "--port") == 0 && alr_parse_number(value, 0, UINT16_MAX, &number)) {
            options->port = (uint16_t)number;
        } else {
            return false;
        }
    }
    return arguments->count % 2 == 0 && options->folder != NULL;
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    struct alr_server_options options;
    int code = 0;
    if (alr_process_launcher(&code)) {
        return code;
    }
    if (!alr_platform_start(argc, argv, &arguments)) {
        return alr_program_error("The program cannot read its arguments.");
    }
    if (alr_program_wants_version(&arguments)) {
        return alr_program_version("alr-target");
    }
    /* Only for the Target Tool itself. See target/holder.h. */
    if (arguments.count == 3 && strcmp(arguments.values[1], "hold") == 0) {
        return alr_holder_run(arguments.values[2]);
    }
    if (arguments.count < 2 || !read_options(&arguments, &options)) {
        return alr_program_usage(usage);
    }
    if (strcmp(arguments.values[1], "run") == 0) {
        return alr_server_run(&options);
    }
    if (strcmp(arguments.values[1], "password") == 0) {
        return alr_set_password(options.folder);
    }
    if (strcmp(arguments.values[1], "key") == 0) {
        return alr_identity_print(options.folder);
    }
    return alr_program_usage(usage);
}
