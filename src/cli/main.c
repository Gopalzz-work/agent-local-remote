#include <stdio.h>
#include <string.h>

#include "cli/broker_check.h"
#include "cli/commands.h"
#include "cli/log.h"
#include "cli/output.h"
#include "common/limits.h"
#include "common/program.h"
#include "common/setup_options.h"
#include "platform/process.h"

struct command {
    const char *name; /* One or two words. */
    int (*run)(const struct alr_arguments *arguments);
    bool has_target; /* The first argument is the Target. The log shows it. */
    const char *usage;
};

static const struct command commands[] = {
    {"compression", alr_command_compression, true,
     "alr compression <target> [on|off]\n"
     "       packets to and from the Target are compressed if this makes them smaller. The setting is for\n"
     "       all Controllers. It applies to new connections"},
    {"connect", alr_command_connect, true, "alr connect <target>"},
    {"controllers", alr_command_controllers, true, "alr controllers <target> [--remove <name or id> [--stop-jobs]]"},
    {"delete", alr_command_delete, true, "alr delete <target> <path> [--folder] [--root]"},
    {"edit", alr_command_edit, true,
     "alr edit <target> <path> --version <version> (--old <text> | --old-file <file>)\n"
     "                (--new <text> | --new-file <file>) [--all] [--root]"},
    {"find", alr_command_find, true, "alr find <target> <folder> <pattern> [--root]   (for example \"*.{c,h}\" or \"src/**/*.c\")"},
    {"job start", alr_command_job_start, true,
     "alr job start <target> [<options>] <command>\n"
     "       alr job start <target> [<options>] --exec <program> [<argument>...]"},
    {"job list", alr_command_job_list, true, "alr job list <target>"},
    {"job read", alr_command_job_read, true, "alr job read <target> <job> [--from <position>] [--follow]"},
    {"job wait", alr_command_job_wait, true, "alr job wait <target> <job> [--limit <seconds>]"},
    {"job send", alr_command_job_send, true, "alr job send <target> <job> [<line>] [--stdin] [--end]"},
    {"job stop", alr_command_job_stop, true, "alr job stop <target> <job>"},
    {"kit", alr_command_kit, false, "alr kit <folder>"},
    {"list", alr_command_list, true, "alr list <target> <folder> [--root]"},
    {"move", alr_command_move, true, "alr move <target> <path> <new path> [--replace] [--root]"},
    {"name", alr_command_name, true, "alr name <target> <name>"},
    {"password", alr_command_password, true, "alr password <target>"},
    {"ping", alr_command_ping, true, "alr ping <target> [--bytes <number>]"},
    {"pull", alr_command_pull, true, "alr pull <target> <path on the Target> <path on this PC> [--root]"},
    {"push", alr_command_push, true,
     "alr push <target> <path on this PC> <path on the Target> [--executable <pattern>]... [--root]\n"
     "       push and pull copy one file or one folder. The last path is the full new path, not the\n"
     "       folder above it. An existing folder keeps its other files. Links are not copied.\n"
     "       --executable \"*.sh\" gives these files the execute permission on Linux"},
    {"read", alr_command_read, true, "alr read <target> <path> [--lines <first>-<last>] [--root]"},
    {"remove", alr_command_remove, true, "alr remove <target> [--stop-jobs]"},
    {"run", alr_command_run, true,
     "alr run <target> [<options>] <command>\n"
     "       alr run <target> [<options>] --exec <program> [<argument>...]"},
    {"script", alr_command_script, true,
     "alr script [<target>]   (a JavaScript program from standard input, for many steps. It needs Bun)\n"
     "       Its functions work on the Target: $, exec, read, write, edit, glob, grep, list, move, rm, push,\n"
     "       pull, copyTo, job and jobs. target(\"<name>\") gives them for another Target, and\n"
     "       targets() lists the known ones. The file\n"
     "       script/alr.d.ts beside alr describes them. An error in the Script gives exit code 1"},
    {"search", alr_command_search, true,
     "alr search <target> <folder or file> <text> [--files <pattern>] [--ignore-case]\n"
     "                  [--root]"},
    {"setup", alr_command_setup, true, ALR_SETUP_USAGE},
    {"stop", alr_command_stop, false, "alr stop"},
    {"info", alr_command_info, true, "alr info <target>"},
    {"ps", alr_command_ps, true, "alr ps <target>"},
    {"kill", alr_command_kill, true, "alr kill <target> <process id>"},
    {"services", alr_command_services, true, "alr services <target>"},
    {"service", alr_command_service, true, "alr service <target> start|stop|restart <name>"},
    {"targets", alr_command_targets, false, "alr targets"},
    {"write", alr_command_write, true, "alr write <target> <path> [--root]   (the content comes from standard input)"},
};

enum { COMMANDS = sizeof commands / sizeof commands[0] };

static int print_usage(void)
{
    /* For each text here: the exit code reports the error, also when stderr is closed. */
    (void)fprintf(stderr, "usage: alr --version\n");
    for (size_t i = 0; i < COMMANDS; i++) {
        (void)fprintf(stderr, "       %s\n", commands[i].usage);
    }
    (void)fprintf(stderr,
                  "\n<target> is an IP address with an optional port, or a name. \"alr targets\" shows the name,\n"
                  "the newest address and the key of each known Target.\n"
                  "\nCommands and the operations on files use the account of the person who did the setup of the\n"
                  "Target. --root uses root, only on Linux.\n"
                  "\nOnly when the person asks for it: \"alr controllers\" with --remove takes the access from another\n"
                  "Controller, \"alr password\" opens a window for a new Tools Password, and \"alr remove\" removes\n"
                  "the access of this Controller. The last Controller also removes the Target Tool.\n"
                  "Both removals show the Jobs of that Controller that still run. --stop-jobs stops them.\n"
                  "\nOptions before the command, for example \"alr --json ping <target>\":\n"
                  "  --json  print one JSON object with exitCode, error, data, stdout and stderr. A command that prints\n"
                  "          a list also gives it in data, as an array of objects. This array is never cut\n"
                  "  --full  do not cut long output\n"
                  "\n"
                  "Without --full, stdout and stderr each show their first 6000 and last 8000 bytes. A line\n"
                  "between them names a file with the full output. Only your user account can read it. It is\n"
                  "deleted by the first command after 1 day. The log of all commands is in the folder \"log\"\n"
                  "of the state folder. Its entries are deleted after 30 days.\n"
                  "\nExit code 255 is an error of alr, for example a lost connection. Each other exit code of\n"
                  "\"alr run\", \"alr job wait\" and \"alr job read --follow\" comes from the remote command.\n"
                  "If the remote command itself returns 255 or a larger number, the last line on stderr starts\n"
                  "with \"note: The command returned\". With --json, the member error is null if the exit code comes from the remote command.\n");
    return ALR_EXIT_ERROR;
}

/* Reads the options before the command. Returns the position of the command, or 0 after an error. */
static int read_options(const struct alr_arguments *arguments, struct alr_output_options *options)
{
    int i = 1;
    while (i < arguments->count && strncmp(arguments->values[i], "--", 2) == 0) {
        if (strcmp(arguments->values[i], "--json") == 0) {
            options->json = true;
        } else if (strcmp(arguments->values[i], "--full") == 0) {
            options->full = true;
        } else {
            return 0;
        }
        i++;
    }
    return i < arguments->count ? i : 0;
}

/* The limit, the JSON option and the log apply to each command here. */
static int run_command(const struct command *command, const struct alr_arguments *arguments,
                       const struct alr_output_options *options)
{
    char folder[ALR_MAX_PATH_BYTES];
    if (!alr_state_folder(folder, sizeof folder)) {
        return alr_program_error("ALR_STATE_DIR must be a full path.");
    }
    if (!alr_log_start(folder, command->name,
                       command->has_target && arguments->count > 0 ? arguments->values[0] : NULL)) {
        (void)fprintf(stderr, "warning: The log cannot be written.\n"); /* The command is more important. */
    }
    alr_output_start(options, folder);
    int code = command->run(arguments);
    if (code == ALR_EXIT_USAGE && !alr_output_is_remote()) {
        code = alr_program_usage(command->usage);
    }
    code = alr_output_finish(code);
    (void)alr_log_end((uint32_t)code); /* The first line is in the log, or the warning was printed. */
    return code;
}

/* Returns the number of arguments that are the name of the command. 0: it is another command. */
static int match(const char *name, const struct alr_arguments *arguments, int first)
{
    const char *second = strchr(name, ' ');
    const char *word = arguments->values[first];
    if (second == NULL) {
        return strcmp(word, name) == 0 ? 1 : 0;
    }
    const size_t length = (size_t)(second - name);
    const bool same = strlen(word) == length && strncmp(word, name, length) == 0 &&
                      first + 1 < arguments->count && strcmp(arguments->values[first + 1], second + 1) == 0;
    return same ? 2 : 0;
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    int launched = 0;
    if (alr_process_launcher(argc, argv, &launched)) { /* Only for "alr script". */
        return launched;
    }
    if (!alr_platform_start(argc, argv, &arguments)) {
        return alr_program_error("The program cannot read its arguments.");
    }
    if (alr_program_wants_version(&arguments)) {
        return alr_program_version("alr");
    }
    if (arguments.count == 2 && strcmp(arguments.values[1], "broker-check") == 0) {
        return alr_broker_check();
    }
    struct alr_output_options options = {0};
    const int first = read_options(&arguments, &options);
    if (options.json && options.full) {
        return alr_program_error("--json and --full cannot be used together. The JSON object names the file "
                                 "with the full output.");
    }
    for (size_t i = 0; first > 0 && i < COMMANDS; i++) {
        const int words = match(commands[i].name, &arguments, first);
        if (words > 0) {
            const struct alr_arguments own = {.count = arguments.count - first - words,
                                              .values = arguments.values + first + words};
            return run_command(&commands[i], &own, &options);
        }
    }
    return print_usage();
}
