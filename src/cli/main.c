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
    {"edit", alr_command_edit,
     "alr edit <target> <path> --version <version> (--old <text> | --old-file <file>)\n"
     "                (--new <text> | --new-file <file>) [--all]"},
    {"ping", alr_command_ping, "alr ping <target> [--bytes <number>]"},
    {"read", alr_command_read, "alr read <target> <path> [--lines <first>-<last>]"},
    {"stop", alr_command_stop, "alr stop"},
    {"write", alr_command_write, "alr write <target> <path>   (the content comes from standard input)"},
};

enum { COMMANDS = sizeof commands / sizeof commands[0] };

static int print_usage(void)
{
    /* The exit code reports the error, also when stderr is closed. */
    (void)fprintf(stderr, "usage: alr --version\n");
    for (size_t i = 0; i < COMMANDS; i++) {
        (void)fprintf(stderr, "       %s\n", commands[i].usage);
    }
    return ALR_EXIT_USAGE;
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
            return code == ALR_EXIT_USAGE ? alr_program_usage(commands[i].usage) : code;
        }
    }
    return print_usage();
}
