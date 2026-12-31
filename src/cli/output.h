#ifndef ALR_CLI_OUTPUT_H
#define ALR_CLI_OUTPUT_H

/* The only way for a command to print. A text of a Target that is not the output of a command must first go through
 * common/safe_text.h. It applies the output limit and the JSON option to each command.
 * The source scan refuses printf, stdout and similar names in cli/cmd_*.c.
 *
 * A command calls alr_output_write or alr_output_text for its output, and alr_program_error for an error
 * of alr. main.c prints that error after all output.
 *
 * Limit: stdout and stderr each show their first and last part. The full text of a cut one is in
 * <state folder>/output. The start is printed immediately, and the last part at the end of the command.
 * The full text can contain secrets. So only the user account can read the file, and the first command
 * after ALR_OUTPUT_KEEP_SECONDS deletes it.
 *
 * JSON: one object in one line on stdout, at the end of the command. See alr_output_finish. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum alr_output_channel { ALR_OUTPUT_STDOUT = 0, ALR_OUTPUT_STDERR = 1 };

struct alr_output_options {
    bool json;
    bool full; /* No limit and no file. Not together with json. */
};

/* Only for main.c. */
void alr_output_start(const struct alr_output_options *options, const char *folder);
/* Prints everything that waits. Returns the exit code of the program. */
int alr_output_finish(int code);
bool alr_output_is_remote(void);

/* Returns false if the output cannot be printed. Then the command must stop. */
bool alr_output_write(enum alr_output_channel channel, const uint8_t *data, size_t size);
/* A text on stdout. Returns the exit code of the command. */
int alr_output_text(const char *text);

/* A value for the member "data" of the JSON object. It has no effect on the plain text. <name> must stay
 * valid. A text has ALR_MAX_RESULT_TEXT_BYTES at most, and the rest is lost. */
void alr_output_data_text(const char *name, const char *value);
void alr_output_data_number(const char *name, uint64_t value);

/* The command returns the exit code of a remote command: return alr_output_remote_code(code). */
int alr_output_remote_code(uint32_t code);

#endif
