#ifndef ALR_COMMON_RELEASE_H
#define ALR_COMMON_RELEASE_H

/* The version of this program, and the comparison of two versions: three numbers with points. */

#include <stdbool.h>

const char *alr_release(void);
/* The Target Tool refuses the requests of a Controller with an older version. */
const char *alr_release_oldest_controller(void);

/* True if <version> is newer than <other>. A text that is not a version is never newer or older. */
bool alr_release_newer(const char *version, const char *other);

#endif
