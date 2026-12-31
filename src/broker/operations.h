#ifndef ALR_BROKER_OPERATIONS_H
#define ALR_BROKER_OPERATIONS_H

/* The operations that the Broker does itself. A request for them names no Target. To add one, add its
 * number to common/operations.h, and one function and one line to the table in operations.c. */

#include <stdint.h>

#include "common/operations.h"

void alr_broker_operation(uint16_t id, struct alr_result *result);

#endif
