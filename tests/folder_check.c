#include <stdio.h>

#include "platform/platform.h"
#include "platform/walk.h"

/* Deletes a folder in single steps. Before each step it prints the event and the path, and waits for a line. So
 * folder_race.test.ts can change the folder between two steps. A test with the alr command cannot do this at
 * an exact point. Usage: folder_check <path> */

static bool wait_for_line(void)
{
    char line[8];
    return fflush(stdout) == 0 && fgets(line, sizeof line, stdin) != NULL;
}

static enum alr_disk_status act(struct alr_walk *walk, enum alr_walk_event event)
{
    if (event == ALR_WALK_ENTRY && walk->entry.kind == ALR_ENTRY_FOLDER) {
        const enum alr_disk_status status = alr_walk_enter(walk);
        return status == ALR_DISK_CHANGED ? alr_walk_remove(walk) : status;
    }
    return event == ALR_WALK_ERROR ? walk->status : alr_walk_remove(walk);
}

int main(int argc, char *argv[])
{
    static struct alr_walk walk;
    static const char *const names[] = {"entry", "leave", "error"};
    struct alr_arguments arguments;
    if (!alr_platform_start(argc, argv, &arguments) || arguments.count != 2) {
        return 1;
    }
    enum alr_disk_status status = alr_walk_start_at(&walk, arguments.values[1], ALR_FOLDER_DELETE);
    if (status != ALR_DISK_OK) {
        (void)printf("%s\n", alr_disk_text(status)); /* The exit code reports the error. */
        return 1;
    }
    for (enum alr_walk_event event = alr_walk_next(&walk); event != ALR_WALK_END; event = alr_walk_next(&walk)) {
        if (printf("%s %s\n", names[event], walk.path) < 0 || !wait_for_line()) {
            return 1;
        }
        status = act(&walk, event);
        if (status != ALR_DISK_OK && printf("failed: %s\n", alr_disk_text(status)) < 0) {
            return 1;
        }
    }
    alr_walk_stop(&walk);
    return printf("end\n") > 0 ? 0 : 1;
}
