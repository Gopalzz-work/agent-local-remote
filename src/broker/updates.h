#ifndef ALR_BROKER_UPDATES_H
#define ALR_BROKER_UPDATES_H

/* Gives an older Target Tool the program of this version. The programs for all systems are in the folder "kit"
 * beside this program. The requests to the Target wait until the new version answers. They do not wait if
 * a long command on the Target must end first, and after a problem: then the old version does them. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "link/link.h"
#include "platform/disk.h"

enum alr_update_phase {
    /* The version of the Target is not known. */
    ALR_UPDATE_NEW,
    ALR_UPDATE_ASKS,
    ALR_UPDATE_SENDS,
    /* The Target checks the program. */
    ALR_UPDATE_SENT,
    /* The Target has the program, but it does other requests first. */
    ALR_UPDATE_LATER,
    /* The Target ends the connection and starts the new version. The Broker must connect again. */
    ALR_UPDATE_RESTARTS,
    ALR_UPDATE_OVER
};

struct alr_update {
    enum alr_update_phase phase;
    struct alr_stream *stream;
    struct alr_disk_file file;
    uint64_t deadline;
    uint64_t next_try;
    uint32_t tries;
    bool new_connection; /* This is the connection after the restart. */
    bool script_follows; /* The setup script is the next file. */
    char script[ALR_MAX_PATH_BYTES];
    size_t block_size;
    uint8_t block[ALR_BLOCK_BYTES];
    char problem[ALR_MAX_UPDATE_PROBLEM_BYTES]; /* Why the Target has an old version, or "". */
};

void alr_update_reset(struct alr_update *update);
/* Call it in each pass while the connection is ready. Returns true if something moved. */
bool alr_update_work(struct alr_update *update, struct alr_link *link, uint64_t now);
/* The connection ended, so its streams are not valid. */
void alr_update_disconnected(struct alr_update *update);

/* True: a request must wait. */
bool alr_update_holds(const struct alr_update *update);
/* True: the end of the connection is normal, and a new connection must follow. */
bool alr_update_reconnects(const struct alr_update *update);
/* Another Controller updates the Target, which refused a request for this reason. The next requests wait for the new
 * version, because the old one ends its connections now. */
void alr_update_by_other(struct alr_update *update, uint64_t now);
/* The new version refuses this Controller. */
void alr_update_stop_waiting(struct alr_update *update);
/* True if it is time for the next connection. */
bool alr_update_try_now(struct alr_update *update, uint64_t now);

#endif
