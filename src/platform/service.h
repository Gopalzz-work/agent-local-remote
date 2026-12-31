#ifndef ALR_PLATFORM_SERVICE_H
#define ALR_PLATFORM_SERVICE_H

/* The Windows service. On Linux the service manager starts "alr-target run", so there is no other work. */

#include <stdbool.h>

/* Tells the service manager that this process starts. If the manager stops the service, the process ends.
 * Returns false if no service manager started this process. */
bool alr_service_open(void);
/* The service can now do its work. Without alr_service_open, it does nothing. */
void alr_service_ready(void);
/* The service cannot do its work, and the process ends soon. */
void alr_service_failed(void);

#endif
