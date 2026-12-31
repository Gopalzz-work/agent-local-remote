#ifndef ALR_FUZZ_SECRETS_H
#define ALR_FUZZ_SECRETS_H

#include "access/password.h"

#define FUZZ_PASSWORD "correct horse battery"

/* Calculates the keys of FUZZ_PASSWORD one time, because 600000 iterations are slow. After it, each call of
 * alr_scram_derive gives these keys. */
void fuzz_make_keys(struct alr_verifier *verifier);
/* Random numbers are the same in each run of an input. */
void fuzz_reset_random(void);

#endif
