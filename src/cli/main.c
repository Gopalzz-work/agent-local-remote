#include <stdio.h>
#include <string.h>

#include "cli/commands.h"
#include "common/program.h"

struct command {
    const char *name;
    int (*run)(const struct alr_arguments *arguments);
    const char *usage;
};

static const struct command commands[] = {
    {"connect", alr_command_connect, "alr connect <target>"},
    {"ping", alr_command_ping, "alr ping <target> [--bytes <number>]"},
    {"run", alr_command_run,
     "alr run <target> [<options>] <command>\n"
     "       alr run <target> [<options>] --exec <program> [<argument>...]"},
    {"stop", alr_command_stop, "alr stop"},
    {"info", alr_command_info, "alr info <target>"},
    {"ps", alr_command_ps, "alr ps <target>"},
    {"kill", alr_command_kill, "alr kill <target> <process id>"},
    {"services", alr_command_services, "alr services <target>"},
    {"service", alr_command_service, "alr service <target> start|stop|restart <name>"},
};

enum { COMMANDS = sizeof commands / sizeof commands[0] };

static int print_usage(void)
{
    /* The exit code reports the error, also when stderr is closed. */
    (void)fprintf(stderr, "usage: alr --version\n");
    for (size_t i = 0; i < COMMANDS; i++) {
        (void)fprintf(stderr, "       %s\n", commands[i].usage);
    }
    (void)fprintf(stderr,
                  "\nExit code 255 is an error of alr, for example a lost connection. Each other exit code of\n"
                  "\"alr run\" comes from the remote command. If the remote command itself returns 255 or a\n"
                  "larger number, the last line on stderr starts with \"note: The command returned\".\n");
    return ALR_EXIT_ERROR;
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    if (!alr_platform_start(argc, argv, &arguments)) {
        return alr_program_error("The program cannot read its arguments.");
    }
    if (alr_program_wants_version(&arguments)) {
        return alr_program_version("alr");
    }
    for (size_t i = 0; arguments.count >= 2 && i < COMMANDS; i++) {
        if (strcmp(arguments.values[1], commands[i].name) == 0) {
            const struct alr_arguments own = {.count = arguments.count - 2, .values = arguments.values + 2};
            const int code = commands[i].run(&own);
            const bool usage = code == ALR_EXIT_USAGE && commands[i].run != alr_command_run;
            return usage ? alr_program_usage(commands[i].usage) : code;
        }
    }
    return print_usage();
}
