#include "platform/memory.h"
#include "target/visit.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>

#include "common/bytes.h"

_Static_assert(ALR_MAX_RECORD_BYTES >= ALR_MAX_FILE_PATH_BYTES + ALR_MAX_FOUND_LINE_BYTES + ALR_SEARCH_HEADER_BYTES +
                                           ALR_FOUND_SIZE_BYTES,
               "the largest record must fit");

static struct alr_visit *visits; /* ALR_MAX_FOLDER_REQUESTS entries. */

bool alr_visit_open(void)
{
    visits = alr_start_memory(ALR_MAX_FOLDER_REQUESTS, sizeof *visits);
    return visits != NULL;
}

struct alr_visit *alr_visit_get(const struct alr_request *request)
{
    size_t count = 0;
    for (size_t i = 0; i < ALR_MAX_FOLDER_REQUESTS; i++) {
        count += visits[i].used && visits[i].controller == request->controller ? 1U : 0U;
    }
    if (count >= ALR_MAX_FOLDER_REQUESTS_PER_CONTROLLER) {
        return NULL;
    }
    for (size_t i = 0; i < ALR_MAX_FOLDER_REQUESTS; i++) {
        struct alr_visit *visit = &visits[i];
        if (!visit->used) {
            visit->used = true;
            visit->controller = request->controller;
            visit->ended = false;
            visit->index = i;
            visit->found = 0;
            visit->failed = 0;
            visit->first_failure[0] = '\0';
            visit->waiting = 0;
            visit->walk.depth = 0;
            return visit;
        }
    }
    return NULL;
}

void alr_visit_free(struct alr_visit *visit)
{
    if (visit != NULL) {
        alr_walk_stop(&visit->walk);
        visit->used = false;
    }
}

static bool send(struct alr_request *request, struct alr_visit *visit)
{
    if (visit->waiting > 0 && alr_stream_send(request->stream, 0, visit->output, visit->waiting) > 0) {
        visit->waiting = 0;
    }
    return visit->waiting == 0;
}

bool alr_visit_ready(struct alr_request *request, struct alr_visit *visit)
{
    return sizeof visit->output - visit->waiting >= ALR_MAX_RECORD_BYTES || send(request, visit);
}

uint8_t *alr_visit_record(struct alr_visit *visit, size_t size)
{
    assert(size + ALR_FOUND_SIZE_BYTES <= sizeof visit->output - visit->waiting);
    uint8_t *place = visit->output + visit->waiting;
    alr_put_u16(place, (uint16_t)size);
    visit->waiting += size + ALR_FOUND_SIZE_BYTES;
    visit->found++;
    visit->ended = visit->found >= ALR_MAX_FOUND;
    return place + ALR_FOUND_SIZE_BYTES;
}

void alr_visit_failed(struct alr_visit *visit, const char *path, enum alr_disk_status status)
{
    if (status == ALR_DISK_MISSING) {
        return;
    }
    if (visit->failed == 0) {
        /* A path that is too long is cut. */
        (void)snprintf(visit->first_failure, sizeof visit->first_failure, "%s: %s", alr_disk_text(status),
                       path[0] == '\0' ? "." : path);
    }
    visit->failed++;
}

bool alr_visit_finish(struct alr_request *request, struct alr_visit *visit)
{
    if (visit->waiting > 0) {
        return send(request, visit);
    }
    char text[ALR_MAX_RESULT_TEXT_BYTES] = "";
    if (visit->found >= ALR_MAX_FOUND) {
        /* A text that is too long is cut. */
        (void)snprintf(text, sizeof text, "The search stopped after %" PRIu32 " results.", visit->found);
    } else if (visit->failed > 0) {
        /* The last part is cut if it is too long. */
        const int length = snprintf(text, sizeof text, "%" PRIu32 " files or folders were not read. The first one: ",
                                    visit->failed);
        assert(length > 0 && (size_t)length < sizeof text);
        /* A text that is too long is cut. */
        (void)snprintf(text + length, sizeof text - (size_t)length, "%s", visit->first_failure);
    }
    alr_request_finish(request, ALR_STATUS_OK, visit->found, text);
    return true;
}
