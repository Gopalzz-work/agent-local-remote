#ifndef ALR_COMMON_ACCESS_H
#define ALR_COMMON_ACCESS_H

/* The packets of the operations that show and change the access to a Target.
 *
 * Operation          Arguments
 * INTRODUCE          name of the PC of the Controller, 1 to ALR_MAX_ADDRESS_BYTES - 1 bytes
 * CONTROLLERS        none
 * REMOVE_CONTROLLER  key ID (32), flags (1)
 * SET_PASSWORD       iterations (4), salt (16), stored key (32), server key (32)
 * LEAVE              flags (1)
 *
 * INTRODUCE: the Broker sends it first on each connection. The name is only a claim of the Controller.
 *
 * CONTROLLERS sends one data packet on channel 0 for each Controller: flags (1), key ID (32), the size of a
 * time (1) and the time when the Controller got access, the same for its last connection, and the name. A
 * time looks like 2026-01-31T23:59:59Z. Size 0, or no name: not known.
 *
 * REMOVE_CONTROLLER removes another Controller and ends its connections.
 *
 * REMOVE_CONTROLLER and LEAVE: a request without the flags is correct too. After the removal, they send one record of
 * common/job.h on channel 0 for each Job of that Controller that runs, and for each Job that runs and has an unknown
 * Controller. With ALR_REMOVE_STOPS_JOBS, the Target Tool first stops the Jobs of that Controller and waits for their
 * end, ALR_REMOVED_JOBS_MS at most. Then it sends their last state. It does not stop a Job with an unknown Controller.
 *
 * SET_PASSWORD has the values of SCRAM-SHA-256, not the password. So the Target never gets the password.
 *
 * LEAVE removes the Controller that asks. If no other one has access, it also removes the Target Tool. The
 * code of a good result is an enum alr_leave_code. With ALR_LEFT_AND_REMOVES it sends no records, because the removal of
 * the Target Tool stops all Jobs. */

enum { ALR_CONTROLLER_ASKS = 1 };   /* A flag in the list: the Controller that asks. */
enum { ALR_REMOVE_STOPS_JOBS = 1 }; /* A flag of REMOVE_CONTROLLER and LEAVE. */

enum alr_leave_code {
    /* Other Controllers have access, so the Target Tool stays. */
    ALR_LEFT = 0,
    /* The Target Tool removes itself some seconds later. */
    ALR_LEFT_AND_REMOVES = 1,
    /* No other Controller has access, but the Setup Kit did not install this Target Tool. */
    ALR_LEFT_NOT_INSTALLED = 2
};

#endif
