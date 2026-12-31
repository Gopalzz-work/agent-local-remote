/* jobs.test.ts loads this library into the Target Tool on Linux. The start of a program then takes longer, as on a
 * PC with much load. */
#include <time.h>

/* From <unistd.h>, which only the platform layer can include. */
extern char **environ;
int execvp(const char *file, char *const argv[]);
int execvpe(const char *file, char *const argv[], char *const envp[]);

int execvp(const char *file, char *const argv[])
{
    const struct timespec delay = {.tv_sec = 1};
    (void)nanosleep(&delay, NULL); /* A shorter delay is not a problem. */
    return execvpe(file, argv, environ);
}
