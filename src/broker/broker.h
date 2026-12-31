#ifndef ALR_BROKER_BROKER_H
#define ALR_BROKER_BROKER_H

#include <stdbool.h>
#include <stdint.h>

/* Serves local requests until alr_broker_stop, or until there was no request for <idle_seconds>.
 * If another Broker runs, it does nothing. Returns the exit code of the program. */
int alr_broker_run(const char *folder, uint32_t idle_seconds);

/* Ends alr_broker_run soon. The results that are ready still go out. */
void alr_broker_stop(void);

/* True if only one program is connected: the one that asks. */
bool alr_broker_has_one_client(void);

#endif
