#ifndef ALR_CLI_COMMANDS_H
#define ALR_CLI_COMMANDS_H

/* The commands of the CLI. To add one, write its function in a new file cli/cmd_<name>.c, add it here,
 * and add one line to the table in main.c. A command prints only through cli/output.h. Then it has the
 * output limit, the JSON option and the log. */

#include "platform/platform.h"

/* A command gets its own arguments, without the name of the command. It returns the exit code.
 * ALR_EXIT_USAGE prints the usage text of the command. */
int alr_command_compression(const struct alr_arguments *arguments);
int alr_command_connect(const struct alr_arguments *arguments);
int alr_command_controllers(const struct alr_arguments *arguments);
int alr_command_delete(const struct alr_arguments *arguments);
int alr_command_edit(const struct alr_arguments *arguments);
int alr_command_find(const struct alr_arguments *arguments);
/* Each action of "alr job" is a command of its own. */
int alr_command_job_start(const struct alr_arguments *arguments);
int alr_command_job_list(const struct alr_arguments *arguments);
int alr_command_job_read(const struct alr_arguments *arguments);
int alr_command_job_wait(const struct alr_arguments *arguments);
int alr_command_job_send(const struct alr_arguments *arguments);
int alr_command_job_stop(const struct alr_arguments *arguments);
int alr_command_kit(const struct alr_arguments *arguments);
int alr_command_list(const struct alr_arguments *arguments);
int alr_command_move(const struct alr_arguments *arguments);
int alr_command_name(const struct alr_arguments *arguments);
int alr_command_password(const struct alr_arguments *arguments);
int alr_command_ping(const struct alr_arguments *arguments);
int alr_command_pull(const struct alr_arguments *arguments);
int alr_command_push(const struct alr_arguments *arguments);
int alr_command_read(const struct alr_arguments *arguments);
int alr_command_remove(const struct alr_arguments *arguments);
int alr_command_run(const struct alr_arguments *arguments);
int alr_command_script(const struct alr_arguments *arguments);
int alr_command_search(const struct alr_arguments *arguments);
int alr_command_setup(const struct alr_arguments *arguments);
int alr_command_stop(const struct alr_arguments *arguments);
int alr_command_targets(const struct alr_arguments *arguments);
int alr_command_write(const struct alr_arguments *arguments);

/* cmd_system.c */
int alr_command_info(const struct alr_arguments *arguments);
int alr_command_ps(const struct alr_arguments *arguments);
int alr_command_kill(const struct alr_arguments *arguments);
int alr_command_services(const struct alr_arguments *arguments);
int alr_command_service(const struct alr_arguments *arguments);

#endif
