#ifndef ALR_TARGET_JOBS_H
#define ALR_TARGET_JOBS_H

/* The Jobs of this Target. Each running Job has its own process, the holder (target/holder.h). This
 * module starts the holders, finds them again after a restart of the Target Tool, and keeps the list of
 * the Jobs that ended. It knows nothing about the requests of the Controllers: see op_job.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "access/identity.h"
#include "common/limits.h"
#include "link/link.h"

enum alr_job_phase {
    ALR_PHASE_FREE,
    /* The place for a normal command that becomes a Job at this moment. */
    ALR_PHASE_RESERVED,
    /* The holder starts the command. */
    ALR_PHASE_STARTS,
    /* The start was not possible. See <error>. The entry is deleted when it has no users. */
    ALR_PHASE_NOT_STARTED,
    ALR_PHASE_RUNS,
    /* The Job is over. */
    ALR_PHASE_COMPLETE,
    ALR_PHASE_LOST /* It is lost: there is no result. */
};

struct alr_holder_link;

/* Read the members, but do not change them. */
struct alr_job {
    struct alr_holder_link *channel; /* The connection to the holder, while the Job runs. */
    uint64_t end;                    /* The end of the saved output. */
    uint64_t start_time;             /* Seconds since 1970. */
    uint64_t end_time;
    enum alr_job_phase phase;
    uint32_t number;
    /* Requests that use this entry. It stays in the list until all of them leave. */
    uint32_t users;
    uint32_t code;
    bool end_known; /* False for a short time after a restart of the Target Tool. */
    bool stopped;
    bool output_failed;
    uint8_t controller[ALR_TLS_KEY_ID_BYTES]; /* See alr_job_controller_known. */
    char controller_name[ALR_MAX_ADDRESS_BYTES];
    char command[ALR_MAX_JOB_COMMAND_BYTES + 1];
    char folder[ALR_MAX_PATH_BYTES];
    char error[ALR_MAX_RESULT_TEXT_BYTES + 1];
};

/* Reads the Jobs from the state folder. */
bool alr_jobs_open(const char *state_folder);
/* Moves data between this process and the holders. Returns true if something moved. */
bool alr_jobs_step(void);

/* Starts a Job. <request> is the content of ALR_HOLDER_START after the operation. The caller gets one
 * use of the job. NULL: there is no space, and <error> tells why. */
struct alr_job *alr_job_start(const uint8_t *request, size_t size, const char **error);
/* A normal command has a folder and a number too, so that it can become a Job. */
bool alr_job_new_folder(uint32_t *number, char *path, size_t size);
/* NULL: ALR_MAX_JOBS_PER_TARGET Jobs run. Then use one of the next two functions. */
struct alr_job *alr_job_reserve(uint32_t number, const uint8_t controller[ALR_TLS_KEY_ID_BYTES]);
void alr_job_release(struct alr_job *job);
/* The holder saved the command as a Job, and it has no connection now. <end> is the end of its output. False:
 * it did not save it, and the place is still reserved. */
bool alr_job_adopt(struct alr_job *job, uint64_t end);

/* NULL if there is no such Job. */
struct alr_job *alr_job_find(uint32_t number);
/* The Job with the next larger number. NULL after the last one. */
struct alr_job *alr_job_after(uint32_t number);
/* The same, but only for a Job that is not over. It also finds a Job that starts at this moment, and a command that
 * becomes a Job at this moment. Do not join these two. */
struct alr_job *alr_job_active_after(uint32_t number);
/* False: the files of the Job do not tell which Controller started it. */
bool alr_job_controller_known(const struct alr_job *job);
void alr_job_join(struct alr_job *job);
void alr_job_leave(struct alr_job *job);

/* True after the end: no value of the job changes again. */
bool alr_job_over(const struct alr_job *job);

/* The Job then ends a short time later. A Job that starts at this moment ends after its start. */
void alr_job_stop(struct alr_job *job);

/* The input of a Job has one owner at a time. A stream of link/link.h carries it: send the data, then
 * wait for its result. NULL: another one has it, or the holder has no connection now. Try again later. */
struct alr_stream *alr_job_take_input(struct alr_job *job, const void *owner, bool close_after);
/* The stream of this owner. NULL: the connection to the holder was lost. Ask before each use. */
struct alr_stream *alr_job_input(const struct alr_job *job, const void *owner);
void alr_job_release_input(struct alr_job *job, const void *owner);

#endif
