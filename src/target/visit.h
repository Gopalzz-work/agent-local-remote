#ifndef ALR_TARGET_VISIT_H
#define ALR_TARGET_VISIT_H

/* The common part of all operations that visit folders: the walk, the records for the Controller, and the
 * entries that were not possible. ALR_MAX_FOLDER_REQUESTS requests can have one, and the others wait. A Controller
 * that does not read its results keeps its places, so it can have only a part of them. */

#include "common/found.h"
#include "platform/walk.h"
#include "target/operations.h"

struct alr_visit {
    const struct alr_link *link; /* The Controller. NULL: this place is free. */
    bool ended; /* The caller found everything. */
    size_t index;
    uint32_t found;
    uint32_t failed;
    char first_failure[ALR_MAX_RESULT_TEXT_BYTES - 112]; /* Space for the text before it. */
    size_t waiting;
    uint8_t output[ALR_BLOCK_BYTES];
    struct alr_walk walk;
};

/* Gets the memory at the start. False: there is none. */
bool alr_visit_open(void);
/* NULL: all are in use, or this Controller has too many. Try again in the next turn. */
struct alr_visit *alr_visit_get(const struct alr_request *request);
/* NULL is correct too. It also stops the walk. */
void alr_visit_free(struct alr_visit *visit);

/* True: one more record has space. It sends the waiting records if necessary. */
bool alr_visit_ready(struct alr_request *request, struct alr_visit *visit);
/* Adds a record after alr_visit_ready, and counts it. Returns the place for its <size> bytes. */
uint8_t *alr_visit_record(struct alr_visit *visit, size_t size);

/* Counts an entry that was not possible. An entry that another program deleted is not important. */
void alr_visit_failed(struct alr_visit *visit, const char *path, enum alr_disk_status status);

/* Sends the rest and finishes the request. Returns true if something moved. */
bool alr_visit_finish(struct alr_request *request, struct alr_visit *visit);

#endif
