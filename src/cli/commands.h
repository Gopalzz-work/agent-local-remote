#ifndef ALR_CLI_COMMANDS_H
#define ALR_CLI_COMMANDS_H

/* The commands of the CLI. To add one, write its function in a new file cli/cmd_<name>.c, add it here,
 * and add one line to the table in main.c. */

#include "platform/platform.h"

/* A command gets its own arguments, without the name of the command. It returns the exit code.
 * ALR_EXIT_USAGE prints the usage text of the command. */
int alr_command_connect(const struct alr_arguments *arguments);
int alr_command_ping(const struct alr_arguments *arguments);
/* Each code can be the exit code of a remote command. So this one prints its usage itself. */
int alr_command_run(const struct alr_arguments *arguments);
int alr_command_stop(const struct alr_arguments *arguments);

/* cmd_system.c */
int alr_command_info(const struct alr_arguments *arguments);
int alr_command_ps(const struct alr_arguments *arguments);
int alr_command_kill(const struct alr_arguments *arguments);
int alr_command_services(const struct alr_arguments *arguments);
int alr_command_service(const struct alr_arguments *arguments);

#endif
