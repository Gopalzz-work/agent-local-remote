#include <stdio.h>
#include <string.h>

#include "platform/platform.h"

/* A Target Tool with a correct version that does not work. update.test.ts puts it in the Setup Kit. With
 * ALR_TEST_BROKEN=hang it runs but does not answer. Without it, it ends. */

int main(int argc, char *argv[])
{
    char mode[16];
    struct alr_arguments arguments;
    if (!alr_platform_start(argc, argv, &arguments)) {
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        return printf("alr-target %s\n", ALR_TEST_VERSION) > 0 ? 0 : 1;
    }
    if (alr_platform_environment("ALR_TEST_BROKEN", mode, sizeof mode) && strcmp(mode, "hang") == 0) {
        (void)printf("ready on port 1\n"); /* The parent then finds that nothing answers. */
        (void)fflush(stdout);
        for (;;) {
            alr_platform_sleep_ms(1000);
        }
    }
    return 3;
}
