#ifndef ALR_TARGET_CONTROLLERS_H
#define ALR_TARGET_CONTROLLERS_H

/* What a person wants to know about each Controller: its name and dates. This information gives no access.
 * The list trusted_controllers does that. So an error here never stops a connection.
 *
 * File "controllers" in the state folder, one line for each Controller, with a tab between the values: key
 * ID, time when it got access, time of its last connection, name. "-": not known. */

#include <stdint.h>

#include "common/limits.h"
#include "platform/records.h"
#include "tls/tls.h"

/* An empty text: not known. */
struct alr_controller_details {
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    char added[ALR_TIME_BYTES];
    char connected[ALR_TIME_BYTES];
    char name[ALR_MAX_ADDRESS_BYTES];
};

/* Loads the file. <folder> stays in use. */
void alr_controllers_start(const char *folder);

/* NULL: nothing is known. */
const struct alr_controller_details *alr_controllers_find(const uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* These functions save the file. */
void alr_controllers_added(const uint8_t id[ALR_TLS_KEY_ID_BYTES]);
void alr_controllers_connected(const uint8_t id[ALR_TLS_KEY_ID_BYTES]);
/* <name> comes from outside. Control characters in it change to "?". A name that is too long is cut. */
void alr_controllers_named(const uint8_t id[ALR_TLS_KEY_ID_BYTES], const uint8_t *name, size_t size);
void alr_controllers_forget(const uint8_t id[ALR_TLS_KEY_ID_BYTES]);

#endif
