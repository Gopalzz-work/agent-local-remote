#ifndef ALR_BROKER_TARGETS_H
#define ALR_BROKER_TARGETS_H

/* One connection to each Target. All requests to the same address share it. */

#include <stdbool.h>
#include <stdint.h>

#include "broker/updates.h"
#include "common/address.h"
#include "common/known_targets.h"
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
    /* The address belongs to the Target <owner>, but a different PC answered. */
    bool different;
    struct alr_known_target owner;
    char key[ALR_KEY_TEXT_BYTES]; /* The key that the TLS connection proved, or "" before that. */
};

/* <folder> stays in use. */
bool alr_targets_start(const char *folder);
void alr_targets_stop(void);

/* Finds the connection to this name or address, or starts it. Each success needs one alr_target_leave.
 * <key> gets the key that the Target must have, or "" for a new address. The caller must compare it with the
 * key of the connection before it sends a request.
 * NULL: <problem> explains why the text is wrong, or it is NULL if no connection can start. */
struct alr_target *alr_target_join(const char *text, size_t size, uint64_t now, char key[ALR_KEY_TEXT_BYTES],
                                   const char **problem);
void alr_target_leave(struct alr_target *target);

/* True: the connection is over, and no other one follows. */
bool alr_target_lost(const struct alr_target *target);
/* True: a request can start now. */
bool alr_target_ready(const struct alr_target *target);
/* Removes the key, the addresses and the name of the Target from the lists of this Controller. The connection
 * does not change. */
bool alr_target_forget(const struct alr_target *target);

/* Returns true if something moved. */
bool alr_targets_step(uint64_t now);

#endif
