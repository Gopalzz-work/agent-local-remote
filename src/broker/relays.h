#ifndef ALR_BROKER_RELAYS_H
#define ALR_BROKER_RELAYS_H

/* A relay is one request on its way through the Broker: from a local stream to a stream of the
 * Target, and back. The Broker does not look at the data. */

#include <stdbool.h>
#include <stdint.h>

#include "link/link.h"

/* Starts the new requests of one local connection. Returns true if there was one. */
bool alr_relays_accept(struct alr_link *local, uint64_t now);
/* Gives each request one turn. Returns true if something moved. */
bool alr_relays_step(void);
/* Stops all requests of one local connection. Call it before the link closes. */
void alr_relays_drop(const struct alr_link *local);
/* True if a request runs. */
bool alr_relays_busy(void);

#endif
