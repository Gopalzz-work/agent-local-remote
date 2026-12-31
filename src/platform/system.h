#ifndef ALR_PLATFORM_SYSTEM_H
#define ALR_PLATFORM_SYSTEM_H

/* The state of this PC, its processes and its services. These functions can wait for a long time, for
 * example for a slow service. So the event loop of the Target Tool must not call them: see
 * target/system_helper.c. One thread can use them, and one list at a time. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "common/system.h"

/* A number that the system did not give, for example because a right is missing. A text is then "". */
#define ALR_SYSTEM_UNKNOWN UINT64_MAX

struct alr_system_info {
    char host[ALR_MAX_SYSTEM_TEXT_BYTES];
    const char *system;
    char version[ALR_MAX_SYSTEM_TEXT_BYTES];
    const char *architecture;
    char processor[ALR_MAX_SYSTEM_TEXT_BYTES];
    uint64_t processors;
    uint64_t memory;
    uint64_t memory_free; /* What programs can still get. */
    uint64_t uptime_seconds;
};

struct alr_disk_info {
    char path[ALR_MAX_SYSTEM_TEXT_BYTES];
    char type[ALR_MAX_SYSTEM_TEXT_BYTES];
    uint64_t size;
    uint64_t free;
};

struct alr_address_info {
    char network[ALR_MAX_SYSTEM_TEXT_BYTES];
    char address[ALR_MAX_SYSTEM_TEXT_BYTES]; /* With the length of the network prefix. */
};

struct alr_process_info {
    uint32_t id;
    uint32_t parent;
    char user[ALR_MAX_SYSTEM_TEXT_BYTES];
    uint64_t memory;
    uint64_t cpu_seconds;
    char name[ALR_MAX_SYSTEM_TEXT_BYTES];
    char command[ALR_MAX_COMMAND_TEXT_BYTES];
};

/* The texts have the same meaning on each system. See alr_system_next_service. */
struct alr_service_info {
    char name[ALR_MAX_SYSTEM_TEXT_BYTES];
    const char *state;
    const char *start;
    uint64_t process; /* 0: none. */
    char title[ALR_MAX_SYSTEM_TEXT_BYTES];
};

/* Why something is not possible, for the person or the agent. */
struct alr_system_error {
    char text[ALR_MAX_RESULT_TEXT_BYTES];
};

void alr_system_info(struct alr_system_info *info);

/* Each list: call it until it returns false. An error text that is not empty then tells that the list is
 * not complete. Network disks are not in the list, because a lost one can block for minutes. */
bool alr_system_next_disk(struct alr_disk_info *disk);
bool alr_system_next_address(struct alr_address_info *address, struct alr_system_error *error);
bool alr_system_next_process(struct alr_process_info *process, struct alr_system_error *error);
/* state: running, finished (Linux: it did its work and ended), stopped, starting, stopping, paused,
 * failed (Linux). start: automatic (with the system), manual, disabled (it cannot start). */
bool alr_system_next_service(struct alr_service_info *service, struct alr_system_error *error);

/* Stops one process and waits for its end. */
bool alr_system_stop_process(uint32_t id, struct alr_process_info *process, struct alr_system_error *error);

/* Waits until the service has the new state. A start of a service that runs is not an error, and a stop
 * of a stopped one is not an error. A stop of the service that has the process <protected_process> is
 * refused. */
bool alr_system_change_service(enum alr_service_action action, const char *name, uint32_t protected_process,
                               struct alr_service_info *service, struct alr_system_error *error);

#endif
