#ifndef ALR_TARGET_REQUESTS_H
#define ALR_TARGET_REQUESTS_H

/* The requests of all Controllers that run now. */

#include <stdbool.h>

#include "link/link.h"

/* Starts the new requests of one connection. Returns true if there was one. */
bool alr_requests_accept(struct alr_link *link);
/* Gives each request one turn. Returns true if something moved. */
bool alr_requests_step(void);
/* Stops all requests of one connection. Call it before the link closes. */
void alr_requests_drop(const struct alr_link *link);

#endif
