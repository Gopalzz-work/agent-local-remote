#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/commands.h"
#include "cli/output.h"
#include "common/known_targets.h"
#include "common/program.h"
#include "platform/io.h"

/* These commands use only the list on the Controller. They send nothing to a Target. */

/* A line for one Target always fits. */
enum { LINE_BYTES = ALR_MAX_NAME_CHARS + ALR_ADDRESS_TEXT_BYTES + ALR_KEY_TEXT_BYTES + 32 };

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
    char text[LINE_BYTES];
    alr_output_data_text("name", name);
    alr_output_data_text("address", known.address);
    alr_output_data_text("key", known.key);
    /* A text that is too long is cut. */
    (void)snprintf(text, sizeof text, "The Target %s has the name %s.\n",
                   known.address[0] == '\0' ? target : known.address, name);
    return alr_output_text(text);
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
    alr_output_data_number("count", count);
    alr_output_list("targets");
    if (count == 0) {
        return alr_output_text("No Target is known. Use alr connect.\n");
    }
    int code = EXIT_SUCCESS;
    for (size_t i = 0; i < count && code == EXIT_SUCCESS; i++) {
        char text[LINE_BYTES];
        /* 16 characters of the key are sufficient for a person. */
        (void)snprintf(text, sizeof text, "%s\t%s\t%.16s\n", targets[i].name[0] == '\0' ? "-" : targets[i].name,
                       targets[i].address[0] == '\0' ? "-" : targets[i].address, targets[i].key);
        code = alr_output_text(text);
        alr_output_row();
        alr_output_row_known("name", targets[i].name);
        alr_output_row_known("address", targets[i].address);
        alr_output_row_known("key", targets[i].key);
    }
    return code;
}
