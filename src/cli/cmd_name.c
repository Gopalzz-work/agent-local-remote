#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/commands.h"
#include "common/known_targets.h"
#include "common/program.h"
#include "platform/io.h"

/* These commands use only the list on the Controller. They send nothing to a Target. */

static int set_name(const char *folder, const char *target, const char *name)
{
    struct alr_address address;
    struct alr_known_target known;
    if (!alr_io_start()) {
        return alr_program_error("The network functions cannot start.");
    }
    const char *problem = alr_known_find(folder, target, strlen(target), &address, &known);
    alr_io_stop();
    if (problem == NULL && known.key[0] == '\0') {
        problem = "The Controller does not know this Target. Use alr connect.";
    }
    if (problem == NULL) {
        problem = alr_known_set_name(folder, known.key, name);
    }
    if (problem != NULL) {
        return alr_program_error(problem);
    }
    const int printed = printf("The Target %s has the name %s.\n",
                               known.address[0] == '\0' ? target : known.address, name);
    return printed > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}

int alr_command_name(const struct alr_arguments *arguments)
{
    char folder[ALR_MAX_PATH_BYTES];
    if (arguments->count != 2 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const char *name = arguments->values[1];
    if (!alr_name_valid(name, strlen(name))) {
        return alr_program_error("A name starts with an English letter. It has 32 characters at most: letters, "
                                 "digits, \".\", \"-\" and \"_\".");
    }
    if (!alr_state_folder(folder, sizeof folder)) {
        return alr_program_error("ALR_STATE_DIR must be a full path.");
    }
    return set_name(folder, arguments->values[0], name);
}

int alr_command_targets(const struct alr_arguments *arguments)
{
    static struct alr_known_target targets[ALR_MAX_KNOWN_LINES];
    char folder[ALR_MAX_PATH_BYTES];
    size_t count = 0;
    if (arguments->count != 0) {
        return ALR_EXIT_USAGE;
    }
    if (!alr_state_folder(folder, sizeof folder)) {
        return alr_program_error("ALR_STATE_DIR must be a full path.");
    }
    if (!alr_known_list(folder, targets, &count)) {
        return alr_program_error(ALR_KNOWN_ERROR);
    }
    bool printed = count > 0 || printf("No Target is known. Use alr connect.\n") > 0;
    for (size_t i = 0; i < count; i++) {
        /* 16 characters of the key are sufficient for a person. */
        printed = printf("%s\t%s\t%.16s\n", targets[i].name[0] == '\0' ? "-" : targets[i].name,
                         targets[i].address[0] == '\0' ? "-" : targets[i].address, targets[i].key) > 0 &&
                  printed;
    }
    return printed && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
