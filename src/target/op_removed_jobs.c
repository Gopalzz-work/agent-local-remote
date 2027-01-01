#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "platform/platform.h"
#include "target/jobs.h"
#include "target/operations_list.h"

/* The Jobs of a Controller that lost its access. The packets are in common/access.h. */

struct item {
    uint32_t number;
    struct alr_job *job; /* NULL: it still starts, or the start was not possible. */
    bool stop;
};

struct removal {
    struct item items[ALR_MAX_JOBS_PER_TARGET];
    size_t count;
    size_t sent;
    uint64_t deadline;
    uint32_t code;
    bool ready;
};

static struct removal removals[ALR_MAX_REQUESTS];

/* It makes the list here and not later, because the person can connect the same Controller again during the removal. Its
 * new Jobs must continue. Each stop is also due here, so a lost connection does not prevent it. */
void alr_removed_jobs_start(struct alr_request *request, const uint8_t controller[ALR_TLS_KEY_ID_BYTES], bool stop_jobs,
                            uint32_t code)
{
    struct removal *removal = &removals[request->slot];
    assert(removal->count == 0);
    *removal = (struct removal){.deadline = alr_platform_now_ms() + ALR_REMOVED_JOBS_MS, .code = code};
    struct alr_job *job = alr_job_active_after(0);
    while (job != NULL && removal->count < ALR_MAX_JOBS_PER_TARGET) {
        const bool own = memcmp(job->controller, controller, sizeof job->controller) == 0;
        if (own && stop_jobs) {
            alr_job_stop(job);
        }
        if (own || !alr_job_controller_known(job)) {
            removal->items[removal->count] = (struct item){.number = job->number, .stop = own && stop_jobs};
            removal->count++;
        }
        job = alr_job_active_after(job->number);
    }
}

static struct alr_job *find_active(uint32_t number)
{
    struct alr_job *job = alr_job_active_after(number - 1); /* The first number is 1. */
    return job != NULL && job->number == number ? job : NULL;
}

/* True if nothing more will happen to the Job because of this removal. */
static bool settled(struct item *item)
{
    if (item->job == NULL) {
        item->job = alr_job_find(item->number);
        if (item->job == NULL) {
            return find_active(item->number) == NULL;
        }
        alr_job_join(item->job);
    }
    return !item->stop || alr_job_over(item->job);
}

static bool all_settled(struct removal *removal)
{
    bool all = true;
    for (size_t i = 0; i < removal->count; i++) {
        all = settled(&removal->items[i]) && all;
    }
    return all;
}

bool alr_removed_jobs_step(struct alr_request *request)
{
    struct removal *removal = &removals[request->slot];
    if (!removal->ready) {
        removal->ready = all_settled(removal) || alr_platform_now_ms() >= removal->deadline;
        return removal->ready;
    }
    if (removal->sent == removal->count) {
        alr_request_finish(request, ALR_STATUS_OK, removal->code, "");
        return true;
    }
    const struct item *item = &removal->items[removal->sent];
    const struct alr_job *job = item->job == NULL ? find_active(item->number) : item->job;
    /* A Job that ended without a stop is not important here. */
    const bool shown = job != NULL && (item->stop || !alr_job_over(job));
    if (shown && !alr_job_send_record(request, job)) {
        return false;
    }
    removal->sent++;
    return true;
}

void alr_removed_jobs_stop(struct alr_request *request)
{
    struct removal *removal = &removals[request->slot];
    for (size_t i = 0; i < removal->count; i++) {
        if (removal->items[i].job != NULL) {
            alr_job_leave(removal->items[i].job);
        }
    }
    removal->count = 0;
}
