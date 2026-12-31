#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "cli/commands.h"
#include "cli/output.h"
#include "common/limits.h"
#include "common/program.h"
#include "common/setup_options.h"
#include "platform/copy.h"
#include "platform/files.h"
#include "platform/terminal.h"
#include "platform/terminal_run.h"

/* Installs the Target Tool on a Linux PC that has an SSH server. alr-broker does the work in a window that the
 * agent cannot read, because the person types passwords there: see broker/setup.c. */

enum { ANSWER_BYTES = 768, PORT_BYTES = 16 };

static bool has_kit(void)
{
    char kit[ALR_MAX_PATH_BYTES];
    char script[ALR_MAX_PATH_BYTES];
    return alr_copy_source("kit", kit, sizeof kit) && alr_path_join(kit, "setup.sh", script, sizeof script) &&
           alr_copy_exists(script);
}

/* Returns 0 or the exit code of an error. */
static int run_in_window(const struct alr_arguments *arguments)
{
    const char *command[ALR_MAX_SETUP_ARGUMENTS + 3] = {"alr-broker", "setup-window"};
    int code = ALR_EXIT_ERROR;
    for (int i = 0; i < arguments->count; i++) {
        command[i + 2] = arguments->values[i]; /* NULL stays after the last one. */
    }
    switch (alr_terminal_window(command, ALR_SETUP_MS, &code)) {
    case ALR_WINDOW_ENDED:
        /* The window printed the reason. This text is for JSON, and for a window that the person closed. */
        return code == EXIT_SUCCESS ? 0 : alr_program_error("The setup through SSH is not complete.");
    case ALR_WINDOW_TIMEOUT:
        return alr_program_error("The person did not complete the setup in the window in time.");
    default:
        return alr_program_error("No window can open here. The person must run this command in a terminal: "
                                 "alr-broker setup <arguments of alr setup>");
    }
}

int alr_command_setup(const struct alr_arguments *arguments)
{
    struct alr_setup_options options;
    char port[PORT_BYTES] = "";
    char text[ANSWER_BYTES];
    if (!alr_setup_options_read(arguments, &options)) {
        return ALR_EXIT_USAGE;
    }
    if (!alr_terminal_finds("ssh")) {
        return alr_program_error("The program ssh is missing on this PC. On Windows, the person can install the "
                                 "optional feature OpenSSH Client. Or use alr kit and a USB drive.");
    }
    if (!has_kit()) {
        return alr_program_error(
            "The files of the Setup Kit are missing beside the program alr. Install alr again.");
    }
    const int code = run_in_window(arguments);
    if (code != 0) {
        return code;
    }
    if (options.port != 0) {
        (void)snprintf(port, sizeof port, ":%" PRIu32, options.port); /* It always fits. */
    }
    alr_output_data_text("host", options.host);
    /* The host has a limit, so the text fits. */
    (void)snprintf(text, sizeof text,
                   "The Target Tool runs on %s. alr does not use SSH after this.\n"
                   "Next: alr connect <IP address>%s\n"
                   "The person types the Tools Password there one more time. The setup window showed the IP "
                   "address and the port.\n",
                   options.host, port);
    return alr_output_text(text);
}
