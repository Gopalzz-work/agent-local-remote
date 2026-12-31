#ifndef ALR_COMMON_ACCESS_H
#define ALR_COMMON_ACCESS_H

/* The packets of the operations that show and change the access to a Target.
 *
 * Operation          Arguments
 * INTRODUCE          name of the PC of the Controller, 1 to ALR_MAX_ADDRESS_BYTES - 1 bytes
 * CONTROLLERS        none
 * REMOVE_CONTROLLER  key ID (32)
 * SET_PASSWORD       iterations (4), salt (16), stored key (32), server key (32)
 * LEAVE              none
 *
 * INTRODUCE: the Broker sends it first on each connection. The name is only a claim of the Controller.
 *
 * CONTROLLERS sends one data packet on channel 0 for each Controller: flags (1), key ID (32), the size of a
 * time (1) and the time when the Controller got access, the same for its last connection, and the name. A
 * time looks like 2026-01-31T23:59:59Z. Size 0, or no name: not known.
 *
 * REMOVE_CONTROLLER removes another Controller and ends its connections.
 *
 * SET_PASSWORD has the values of SCRAM-SHA-256, not the password. So the Target never gets the password.
 *
 * LEAVE removes the Controller that asks. If no other one has access, it also removes the Target Tool. The
 * code of a good result is an enum alr_leave_code. */

enum { ALR_CONTROLLER_ASKS = 1 }; /* The flag of the Controller that asks. */

enum alr_leave_code {
    /* Other Controllers have access, so the Target Tool stays. */
    ALR_LEFT = 0,
    /* The Target Tool removes itself some seconds later. */
    ALR_LEFT_AND_REMOVES = 1,
    /* No other Controller has access, but the Setup Kit did not install this Target Tool. */
    ALR_LEFT_NOT_INSTALLED = 2
};

#endif
