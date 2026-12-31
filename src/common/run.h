#ifndef ALR_COMMON_RUN_H
#define ALR_COMMON_RUN_H

/* The packets of ALR_OPERATION_RUN.
 *
 * The arguments are a list of fields: the tag (1 byte), the size of the value (2 bytes), the value. A
 * value is UTF-8 text with no null character. The Target Tool refuses a tag that it does not know, so
 * that a new option never gets lost.
 *
 * A command that runs longer than its limit becomes a Job, and the result is ALR_STATUS_BECAME_JOB. Its code is the
 * number of the Job. The last data packet before it is on channel 0: a record with the fields NUMBER, STATE and
 * POSITION of enum alr_job_tag (common/job.h). A read of the Job at this position gives all output that did not come
 * here.
 *
 * If the command cannot become a Job now, a record on channel 0 has only the field NOT_POSSIBLE. It comes one time for
 * each reason.
 *
 * After ALR_STATUS_OK, the code of the result is the exit code of the command. A command that a Linux
 * signal stopped has 128 + the number of the signal. */

enum alr_run_tag {
    /* The text for the shell. Exactly one COMMAND, or one or more ARGUMENT. */
    ALR_RUN_COMMAND = 1,
    /* The program, then each argument. No shell is used. */
    ALR_RUN_ARGUMENT = 2,
    /* A name or a path. Only together with COMMAND. */
    ALR_RUN_SHELL = 3,
    /* A relative path starts at the home folder. */
    ALR_RUN_FOLDER = 4,
    /* NAME=VALUE. The last one with the same name counts. */
    ALR_RUN_ENVIRONMENT = 5,
    /* The seconds until the command becomes a Job, as a decimal number of 1 or more. Without it:
     * ALR_COMMAND_TO_JOB_SECONDS. Not for a START of a Job. */
    ALR_RUN_LIMIT = 6,
    /* The name of the Controller for the list of the Jobs. Not for a START of a Job. */
    ALR_RUN_CONTROLLER = 7,
    /* No value. Run as root, and not as the person who did the setup. Only on Linux. */
    ALR_RUN_ROOT = 16
};

enum { ALR_RUN_FIELD_BYTES = 3 };

/* Channels of the data packets. */
enum alr_run_channel { ALR_RUN_STDIN = 0, ALR_RUN_STDOUT = 1, ALR_RUN_STDERR = 2 };

#endif
