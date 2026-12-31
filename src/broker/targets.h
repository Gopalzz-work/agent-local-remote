#ifndef ALR_BROKER_TARGETS_H
#define ALR_BROKER_TARGETS_H

/* One connection to each Target. All requests to the same address share it. */

#include <stdbool.h>
#include <stdint.h>

#include "broker/updates.h"
#include "common/address.h"
#include "link/secure.h"

struct alr_target {
    struct alr_secure secure;
    struct alr_update update;
    /* The requests that use this entry. It stays until all of them read the error. */
    uint32_t users;
    /* Changes with each new connection of this entry. Streams of an old connection are not valid. */
    uint32_t connection;
    struct alr_address address;
    bool used;
    bool ended; /* The connection is over. The requests can still take a result that came just before. */
    bool introduced; /* The Target got the name of this PC. */
    bool unknown; /* The Controller does not know its key. */
};

/* <folder> stays in use. */
bool alr_targets_start(const char *folder);
void alr_targets_stop(void);

/* Finds the connection to this address, or starts it. Each success needs one alr_target_leave.
 * NULL: all entries are in use, or the address is not possible. */
struct alr_target *alr_target_join(const struct alr_address *address, uint64_t now);
void alr_target_leave(struct alr_target *target);

/* True: the connection is over, and no other one follows. */
bool alr_target_lost(const struct alr_target *target);
/* True: a request can start now. */
bool alr_target_ready(const struct alr_target *target);
/* Removes the key of the Target from the list of this Controller. The connection does not change. */
bool alr_target_forget(const struct alr_target *target);

/* Returns true if something moved. */
bool alr_targets_step(uint64_t now);

#endif
