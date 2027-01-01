#ifndef ALR_TARGET_REQUESTS_H
#define ALR_TARGET_REQUESTS_H

/* The requests of all Controllers that run now. */

#include <stdbool.h>

#include "link/link.h"
#include "target/operations.h"

/* Starts the new requests of one connection. Returns true if there was one. */
bool alr_requests_accept(struct alr_link *link);
/* For the process for the files (target/files.h): the requests come from the Target Tool, in its own format. Call it
 * before the first request. <problem>: no operation is possible, and each request gets this text. NULL: there is none. */
void alr_requests_from_tool(const char *problem);
/* Gives each request one turn. Returns true if something moved. */
bool alr_requests_step(void);
/* Stops all requests of one connection. Call it before the link closes. */
void alr_requests_drop(const struct alr_link *link);
/* True if a request that changes data or runs a command did not send its result, of any Controller. A request that waits
 * for the end of the hold does not count. */
bool alr_requests_busy(void);
/* While <hold> is true, a new request that changes data or runs a command does not start. It starts after the hold. */
void alr_requests_hold(bool hold);
/* Each request that runs or waits, and each new one, gets the result RESTARTS. Call it only if none is busy. */
void alr_requests_refuse(void);
/* The same, but the request with the stream <keep> continues. */
void alr_requests_drop_others(const struct alr_link *link, const struct alr_stream *keep);
/* True if a request of this connection did not send its result. */
bool alr_requests_run(const struct alr_link *link);

#endif
