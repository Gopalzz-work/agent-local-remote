#ifndef ALR_TARGET_REQUESTS_H
#define ALR_TARGET_REQUESTS_H

/* The requests of all Controllers that run now. */

#include <stdbool.h>

#include "link/link.h"
#include "target/operations.h"

/* Starts the new requests of one connection. Returns true if there was one. */
bool alr_requests_accept(struct alr_link *link);
/* Gives each request one turn. Returns true if something moved. */
bool alr_requests_step(void);
/* Stops all requests of one connection. Call it before the link closes. */
void alr_requests_drop(const struct alr_link *link);
/* True if no other request runs, of any Controller. */
bool alr_requests_only(const struct alr_request *request);
/* From now on, each new request gets the result RESTARTS. */
void alr_requests_refuse(void);
/* The same, but the request with the stream <keep> continues. */
void alr_requests_drop_others(const struct alr_link *link, const struct alr_stream *keep);
/* True if a request of this connection did not send its result. */
bool alr_requests_run(const struct alr_link *link);

#endif
