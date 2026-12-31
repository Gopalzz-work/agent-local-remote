#include "broker/operations.h"

#include <stddef.h>
#include <stdio.h>

#include "broker/broker.h"

struct broker_operation {
    uint16_t id;
    void (*run)(struct alr_result *result);
};

static void stop(struct alr_result *result)
{
    (void)result; /* The result is OK already. */
    alr_broker_stop();
}

static const struct broker_operation operations[] = {
    {ALR_OPERATION_STOP_BROKER, stop},
};

void alr_broker_operation(uint16_t id, struct alr_result *result)
{
    *result = (struct alr_result){.status = ALR_STATUS_OK};
    for (size_t i = 0; i < sizeof operations / sizeof operations[0]; i++) {
        if (operations[i].id == id) {
            operations[i].run(result);
            return;
        }
    }
    result->status = ALR_STATUS_UNKNOWN_OPERATION;
    (void)snprintf(result->text, sizeof result->text,
                   "The Broker does not know this operation, or the request names no Target.");
}
