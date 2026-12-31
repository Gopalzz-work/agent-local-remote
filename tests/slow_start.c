/* jobs.test.ts and run.test.ts load this library into the Target Tool on Linux. The start of a program and each pass
 * of an event loop then take longer, as on a PC with much load. */
#include <stddef.h>
#include <time.h>

/* From <unistd.h>, <dlfcn.h> and <poll.h>, which only the platform layer can include. */
struct pollfd;
extern char **environ;
void *dlsym(void *library, const char *name);
int execvp(const char *file, char *const argv[]);
int execvpe(const char *file, char *const argv[], char *const envp[]);
int ppoll(struct pollfd *files, unsigned long count, const struct timespec *limit, const void *mask);
/* glibc uses this name if the compiler adds checks. NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */
int __ppoll_chk(struct pollfd *files, unsigned long count, const struct timespec *limit, const void *mask, size_t size);

typedef int (*wait_function)(struct pollfd *, unsigned long, const struct timespec *, const void *);

int execvp(const char *file, char *const argv[])
{
    const struct timespec delay = {.tv_sec = 1};
    (void)nanosleep(&delay, NULL); /* A shorter delay is not a problem. */
    return execvpe(file, argv, environ);
}

int ppoll(struct pollfd *files, unsigned long count, const struct timespec *limit, const void *mask)
{
    const struct timespec delay = {.tv_nsec = 100000000};
    union {
        void *symbol;
        wait_function function;
    } real;
    /* The value of RTLD_NEXT. NOLINTNEXTLINE(performance-no-int-to-ptr) */
    real.symbol = dlsym((void *)-1L, "ppoll");
    const int result = real.function(files, count, limit, mask);
    (void)nanosleep(&delay, NULL); /* A shorter delay is not a problem. */
    return result;
}

/* NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp): see above. */
int __ppoll_chk(struct pollfd *files, unsigned long count, const struct timespec *limit, const void *mask, size_t size)
{
    (void)size; /* The Target Tool gives a correct size. */
    return ppoll(files, count, limit, mask);
}
