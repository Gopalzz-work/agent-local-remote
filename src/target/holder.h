#ifndef ALR_TARGET_HOLDER_H
#define ALR_TARGET_HOLDER_H

/* A Job holder: a process of its own that starts one command and keeps it. It continues when the Target
 * Tool stops, and a new Target Tool connects to it again.
 *
 * All that the two sides share is in this file and in job_output.h. An old holder can meet a newer
 * Target Tool, so a number never gets a new meaning.
 *
 * Files in the folder of a Job:
 *   lock      The holder has this lock while it runs. A free lock and no result: the Job is lost.
 *   endpoint  The name of the local connection.
 *   info      Fields (common/fields.h) with enum alr_holder_tag. It exists after a good start.
 *   result    The same, at the end of the Job. After it, the holder ends.
 *   0, 1, ... The output.
 *
 * The local connection uses the packets of link/link.h. The Target Tool opens the streams. */

#define ALR_HOLDER_LOCK_FILE "lock"
#define ALR_HOLDER_ENDPOINT_FILE "endpoint"
#define ALR_HOLDER_INFO_FILE "info"
#define ALR_HOLDER_RESULT_FILE "result"

enum alr_holder_operation {
    /* The ID of the Controller (32), the size of its name (1), its name, then the fields of common/run.h.
     * The stream stays open, as with FOLLOW. A command that cannot start gives FAILED with a text. */
    ALR_HOLDER_START = 1,
    /* The holder sends fields with ALR_HOLDER_POSITION, at once and after each change. It sends the first
     * ones when the command runs. The result comes after the end of the Job, when the result file is
     * complete. */
    ALR_HOLDER_FOLLOW = 2,
    /* Flags (1): 1 = close the input after it. The data is the input. The result comes when the command
     * has all of it. */
    ALR_HOLDER_INPUT = 3,
    /* Stops the command and its child processes. */
    ALR_HOLDER_STOP = 4
};

enum { ALR_HOLDER_INPUT_CLOSE = 1 };

enum alr_holder_tag {
    ALR_HOLDER_CONTROLLER_ID = 1,
    ALR_HOLDER_CONTROLLER_NAME = 2,
    ALR_HOLDER_COMMAND = 3,
    /* Seconds since 1970. */
    ALR_HOLDER_START_TIME = 4,
    ALR_HOLDER_END_TIME = 5,
    ALR_HOLDER_CODE = 6,
    /* 1: a request stopped it. */
    ALR_HOLDER_STOPPED = 7,
    ALR_HOLDER_POSITION = 8,
    ALR_HOLDER_OUTPUT_FAILED = 9
};

/* The program "alr-target hold <folder>". It writes the name of its local connection to stdout. Returns
 * the exit code. */
int alr_holder_run(const char *folder);

#endif
