#ifndef ALR_COMMON_JOB_H
#define ALR_COMMON_JOB_H

/* The packets of the operations ALR_OPERATION_JOB_*. Numbers have the highest byte first.
 *
 * Operation  Arguments                                     Data from the Controller
 * START      size of the name (1), name of the Controller, fields of common/run.h
 * LIST       none
 * READ       Job (4), flags (1), position (8)
 * WAIT       Job (4), time limit in ms (4), 0 = none
 * SEND       Job (4), flags (1)                            the input, then END
 * STOP       Job (4)
 *
 * The code of a good START is the number of the Job. LIST sends one record for each Job, each one in its
 * own data packet. READ, WAIT and STOP send the record of the Job as the last data packet, and their
 * code is the exit code of the Job (0 if it still runs). STOP waits for the end of the Job.
 *
 * A position is a place in the output. 0 is the start. The other ones come from the record of a READ. A
 * caller must not calculate with them. */

enum { ALR_JOB_READ_FOLLOW = 1 };  /* Wait for more output, until the Job ends. */
enum { ALR_JOB_SEND_CLOSE = 1 };   /* Then the Job reads the end of its input. */

/* Channels of the data packets from the Target. 1 and 2 are stdout and stderr, as in common/run.h. */
enum alr_job_channel {
    ALR_JOB_RECORD = 0,
    /* The middle of the output was deleted. The content is the approximate number of bytes (8). */
    ALR_JOB_GAP = 3
};

enum alr_job_state {
    ALR_JOB_RUNS = 1,
    ALR_JOB_ENDED = 2,
    ALR_JOB_STOPPED = 3,
    /* It did not end normally, and nobody knows its exit code. For example, the Target restarted. */
    ALR_JOB_LOST = 4
};

/* The fields of a record, in the format of common/fields.h. A number has 8 bytes. */
enum alr_job_tag {
    ALR_JOB_NUMBER = 1,
    ALR_JOB_STATE = 2,
    ALR_JOB_CODE = 3,
    /* How long it runs or ran, in seconds. */
    ALR_JOB_SECONDS = 4,
    /* The start of the command. */
    ALR_JOB_COMMAND = 5,
    /* The Controller that started it. It selected the name, but the ID is the checked ID of its key. Without these two
     * fields, the Target does not know the Controller. */
    ALR_JOB_CONTROLLER_NAME = 6,
    ALR_JOB_CONTROLLER_ID = 7,
    /* 1: the Controller that asks started it. */
    ALR_JOB_OWN = 8,
    /* Only after READ: the position for the next READ. */
    ALR_JOB_POSITION = 9,
    /* 1: the Target could not save all output, for example because its disk was full. */
    ALR_JOB_OUTPUT_FAILED = 10,
    /* Only in a record of RUN with no other field: enum alr_job_refusal. The command passed its limit, and it stays a
     * normal command until the reason ends. */
    ALR_JOB_NOT_POSSIBLE = 11
};

enum alr_job_refusal {
    /* ALR_MAX_JOBS_PER_TARGET Jobs run. */
    ALR_JOB_NO_PLACE = 1,
    /* The Controller still sends input. */
    ALR_JOB_HAS_INPUT = 2
};

#endif
