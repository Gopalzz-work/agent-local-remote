#ifndef ALR_BROKER_TARGETS_H
#define ALR_BROKER_TARGETS_H

/* One connection to each Target. All requests to the same address share it. */

#include <stdbool.h>
#include <stdint.h>

#include "common/address.h"
#include "link/secure.h"

struct alr_target {
    struct alr_secure secure;
    /* The requests that use this entry. It stays until all of them read the error. */
    uint32_t users;
    struct alr_address address;
    bool used;
    bool unknown; /* The Controller does not know its key. */
};

/* <folder> stays in use. */
bool alr_targets_start(const char *folder);
void alr_targets_stop(void);

/* Finds the connection to this address, or starts it. Each success needs one alr_target_leave.
 * NULL: all entries are in use, or the address is not possible. */
struct alr_target *alr_target_join(const struct alr_address *address, uint64_t now);
void alr_target_leave(struct alr_target *target);

/* Returns true if something moved. */
bool alr_targets_step(uint64_t now);

#endif
