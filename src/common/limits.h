#ifndef ALR_COMMON_LIMITS_H
#define ALR_COMMON_LIMITS_H

/* All limits of the three programs. Do not define a limit in another file. */

#include <stdint.h>

/* Commands and Jobs */
#define ALR_MAX_COMMANDS_PER_CONTROLLER 16U
#define ALR_MAX_JOBS_PER_TARGET 32U
#define ALR_MAX_JOB_OUTPUT_BYTES (UINT64_C(64) * 1024 * 1024)
/* A command that runs longer becomes a Job. */
#define ALR_COMMAND_TO_JOB_SECONDS 120U

/* Files. A copy has no size limit. */
#define ALR_MAX_EDIT_FILE_BYTES (UINT64_C(16) * 1024 * 1024)

/* Packets. A smaller packet is not compressed. */
#define ALR_MIN_COMPRESS_BYTES 512U

/* TLS. Encrypted bytes that wait in each direction. It has space for one full TLS record. */
#define ALR_TLS_BUFFER_BYTES (UINT64_C(17) * 1024)
/* The certificate of the other side. One with an ML-DSA-65 key has less than 6 KB. */
#define ALR_TLS_MAX_CERTIFICATE_BYTES 16384

/* Tools Password */
#define ALR_MIN_PASSWORD_CHARS 12U
#define ALR_MAX_WRONG_PASSWORDS 5U
/* The first wait after too many wrong passwords. Each next wait is longer. */
#define ALR_FIRST_LOCKOUT_SECONDS 60U

/* Broker and log on the Controller */
#define ALR_BROKER_IDLE_SECONDS (30U * 60U)
#define ALR_LOG_KEEP_DAYS 30U

#endif
