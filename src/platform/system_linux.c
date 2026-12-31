#include "platform/system.h"

#include <arpa/inet.h>
#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <mntent.h>
#include <net/if.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "common/bytes.h"
#include "platform/platform.h"

/* Some functions of the C library are not safe with threads. The program that uses this file has one
 * thread, and each NOLINT(concurrency-mt-unsafe) below has this reason. */

enum { LINE_BYTES = 4096, PATH_BYTES = 64, DECIMAL = 10, KILOBYTE = 1024, STOP_POLL_MS = 20 };

/* The fields of /proc/<pid>/stat after the name, from 0. */
enum { FIELD_STATE = 0, FIELD_PARENT = 1, FIELD_USER_TIME = 11, FIELD_SYSTEM_TIME = 12, FIELD_START = 19, FIELD_MEMORY = 21, FIELDS = 22 };

struct process_state {
    char name[ALR_MAX_SYSTEM_TEXT_BYTES];
    char state;
    uint64_t fields[FIELDS];
};

/* A text that is too long is cut, but not in the middle of a character. */
static void copy_text(char *to, size_t size, const char *from)
{
    size_t length = strlen(from);
    if (length >= size) {
        length = size - 1;
        while (length > 0 && ((unsigned char)from[length] & 0xC0U) == 0x80U) {
            length--;
        }
    }
    alr_copy(to, from, length);
    to[length] = '\0';
}

/* Reads the start of a small file. Returns the number of bytes, 0 after an error. */
static size_t read_file(const char *path, char *text, size_t size)
{
    size_t used = 0;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file == -1) {
        text[0] = '\0';
        return 0;
    }
    ssize_t count = read(file, text, size - 1);
    while (count > 0) {
        used += (size_t)count;
        count = used < size - 1 ? read(file, text + used, size - 1 - used) : 0;
    }
    (void)close(file); /* It was only for reading. */
    text[used] = '\0';
    return used;
}

/* Finds "<key><separator><value>" at the start of a line. */
static bool find_value(const char *path, const char *key, char separator, char *value, size_t size)
{
    char line[LINE_BYTES];
    const size_t length = strlen(key);
    bool found = false;
    FILE *file = fopen(path, "re");
    if (file == NULL) {
        return false;
    }
    while (!found && fgets(line, (int)sizeof line, file) != NULL) {
        const char *at = strchr(line, separator);
        if (at == NULL || strncmp(line, key, length) != 0 || line + length + strspn(line + length, " \t") != at) {
            continue;
        }
        at++;
        at += strspn(at, " \t\"");
        line[strcspn(line, "\r\n")] = '\0';
        size_t end = strlen(at);
        while (end > 0 && strchr(" \t\"", at[end - 1]) != NULL) {
            end--;
        }
        line[(size_t)(at - line) + end] = '\0';
        copy_text(value, size, at);
        found = value[0] != '\0';
    }
    (void)fclose(file); /* It was only for reading. */
    return found;
}

static uint64_t memory_value(const char *key)
{
    char text[PATH_BYTES];
    return find_value("/proc/meminfo", key, ':', text, sizeof text) ? strtoull(text, NULL, DECIMAL) * KILOBYTE
                                                                     : ALR_SYSTEM_UNKNOWN;
}

static const char *architecture_of(const char *machine)
{
    if (strcmp(machine, "x86_64") == 0) {
        return "x64";
    }
    return strcmp(machine, "aarch64") == 0 ? "arm64" : "other";
}

void alr_system_info(struct alr_system_info *info)
{
    static struct utsname kernel;
    struct sysinfo state;
    char name[ALR_MAX_SYSTEM_TEXT_BYTES / 2] = "Linux";
    *info = (struct alr_system_info){.system = "linux", .architecture = "other"};
    if (uname(&kernel) == 0) {
        info->architecture = architecture_of(kernel.machine);
        copy_text(info->host, sizeof info->host, kernel.nodename);
    }
    (void)find_value("/etc/os-release", "PRETTY_NAME", '=', name, sizeof name); /* It keeps "Linux". */
    /* Both parts are short enough. */
    (void)snprintf(info->version, sizeof info->version, "%s, kernel %s", name, kernel.release);
    /* An ARM PC has no name of the processor there. Its model tells more than nothing. */
    if (!find_value("/proc/cpuinfo", "model name", ':', info->processor, sizeof info->processor) &&
        !find_value("/proc/cpuinfo", "Model", ':', info->processor, sizeof info->processor)) {
        copy_text(info->processor, sizeof info->processor, kernel.machine);
    }
    const long processors = sysconf(_SC_NPROCESSORS_ONLN);
    info->processors = processors > 0 ? (uint64_t)processors : ALR_SYSTEM_UNKNOWN;
    info->memory = memory_value("MemTotal");
    info->memory_free = memory_value("MemAvailable");
    info->uptime_seconds = sysinfo(&state) == 0 ? (uint64_t)state.uptime : ALR_SYSTEM_UNKNOWN;
}

/* Disks. */

/* A real disk of this PC. The packages of snap are read-only images and not disks. */
static bool is_disk(const struct mntent *mount)
{
    if (strcmp(mount->mnt_type, "squashfs") == 0) {
        return false;
    }
    return strcmp(mount->mnt_dir, "/") == 0 || strncmp(mount->mnt_fsname, "/dev/", strlen("/dev/")) == 0 ||
           strcmp(mount->mnt_type, "zfs") == 0;
}

/* One disk can be in the list many times, for example for a container. */
static bool is_new_disk(const char *path)
{
    static dev_t seen[ALR_MAX_LISTED_DISKS];
    static size_t count;
    struct stat data;
    if (stat(path, &data) != 0 || count >= ALR_MAX_LISTED_DISKS) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (seen[i] == data.st_dev) {
            return false;
        }
    }
    seen[count] = data.st_dev;
    count++;
    return true;
}

bool alr_system_next_disk(struct alr_disk_info *disk)
{
    static FILE *mounts;
    struct statvfs space;
    if (mounts == NULL) {
        mounts = setmntent("/proc/self/mounts", "re");
    }
    if (mounts == NULL) {
        return false;
    }
    /* NOLINTNEXTLINE(concurrency-mt-unsafe) */
    for (const struct mntent *mount = getmntent(mounts); mount != NULL; mount = getmntent(mounts)) {
        if (!is_disk(mount) || !is_new_disk(mount->mnt_dir) || statvfs(mount->mnt_dir, &space) != 0 ||
            space.f_blocks == 0) {
            continue;
        }
        copy_text(disk->path, sizeof disk->path, mount->mnt_dir);
        copy_text(disk->type, sizeof disk->type, mount->mnt_type);
        disk->size = (uint64_t)space.f_blocks * space.f_frsize;
        disk->free = (uint64_t)space.f_bavail * space.f_frsize;
        return true;
    }
    (void)endmntent(mounts); /* It always returns 1. */
    mounts = NULL;
    return false;
}

/* Addresses. */

static unsigned prefix_length(const uint8_t *mask, size_t size)
{
    unsigned bits = 0;
    for (size_t i = 0; i < size; i++) {
        for (unsigned byte = mask[i]; byte != 0; byte = (byte << 1U) & 0xFFU) {
            bits++;
        }
    }
    return bits;
}

static bool read_address(const struct ifaddrs *item, struct alr_address_info *address)
{
    char text[INET6_ADDRSTRLEN];
    unsigned prefix = 0;
    if (item->ifa_addr == NULL || item->ifa_netmask == NULL || (item->ifa_flags & IFF_UP) == 0 ||
        (item->ifa_flags & IFF_LOOPBACK) != 0) {
        return false;
    }
    if (item->ifa_addr->sa_family == AF_INET) {
        struct sockaddr_in own;
        struct sockaddr_in mask;
        alr_copy(&own, item->ifa_addr, sizeof own);
        alr_copy(&mask, item->ifa_netmask, sizeof mask);
        prefix = prefix_length((const uint8_t *)&mask.sin_addr, sizeof mask.sin_addr);
        if (inet_ntop(AF_INET, &own.sin_addr, text, sizeof text) == NULL) {
            return false;
        }
    } else if (item->ifa_addr->sa_family == AF_INET6) {
        struct sockaddr_in6 own;
        struct sockaddr_in6 mask;
        alr_copy(&own, item->ifa_addr, sizeof own);
        alr_copy(&mask, item->ifa_netmask, sizeof mask);
        prefix = prefix_length((const uint8_t *)&mask.sin6_addr, sizeof mask.sin6_addr);
        if (IN6_IS_ADDR_LINKLOCAL(&own.sin6_addr) ||
            inet_ntop(AF_INET6, &own.sin6_addr, text, sizeof text) == NULL) {
            return false;
        }
    } else {
        return false;
    }
    copy_text(address->network, sizeof address->network, item->ifa_name);
    (void)snprintf(address->address, sizeof address->address, "%s/%u", text, prefix); /* It always fits. */
    return true;
}

bool alr_system_next_address(struct alr_address_info *address, struct alr_system_error *error)
{
    static struct ifaddrs *list;
    static const struct ifaddrs *next;
    if (list == NULL) {
        if (getifaddrs(&list) != 0) {
            /* A text that is too long is cut. */
            (void)snprintf(error->text, sizeof error->text, "Linux does not give the network addresses (error %d).", errno);
            list = NULL;
            return false;
        }
        next = list;
    }
    while (next != NULL) {
        const struct ifaddrs *item = next;
        next = next->ifa_next;
        if (read_address(item, address)) {
            return true;
        }
    }
    freeifaddrs(list);
    list = NULL;
    return false;
}

/* Processes. */

/* The text is "<pid> (<name>) <state> <parent> ...", and the name can have each character. Returns false
 * if the process does not exist or ended. */
static bool read_state(uint32_t id, struct process_state *process)
{
    char path[PATH_BYTES];
    char text[LINE_BYTES];
    (void)snprintf(path, sizeof path, "/proc/%" PRIu32 "/stat", id); /* It always fits. */
    if (read_file(path, text, sizeof text) == 0) {
        return false;
    }
    char *start = strchr(text, '(');
    char *end = strrchr(text, ')');
    if (start == NULL || end == NULL || end < start || end[1] != ' ' || end[2] == '\0') {
        return false;
    }
    *end = '\0';
    copy_text(process->name, sizeof process->name, start + 1);
    process->state = end[2];
    char *at = end + 3;
    for (size_t i = FIELD_PARENT; i < FIELDS; i++) {
        process->fields[i] = strtoull(at, &at, DECIMAL);
    }
    return process->state != 'Z' && process->state != 'X';
}

static void read_user(uint32_t id, char *text, size_t size)
{
    static uid_t last;
    static char last_name[ALR_MAX_SYSTEM_TEXT_BYTES];
    char path[PATH_BYTES];
    struct stat data;
    (void)snprintf(path, sizeof path, "/proc/%" PRIu32, id); /* It always fits. */
    text[0] = '\0';
    if (stat(path, &data) != 0) {
        return;
    }
    if (last_name[0] == '\0' || last != data.st_uid) {
        const struct passwd *user = getpwuid(data.st_uid); /* NOLINT(concurrency-mt-unsafe) */
        last = data.st_uid;
        if (user != NULL) {
            copy_text(last_name, sizeof last_name, user->pw_name);
        } else {
            (void)snprintf(last_name, sizeof last_name, "%u", (unsigned)data.st_uid); /* It always fits. */
        }
    }
    copy_text(text, size, last_name);
}

static void read_command(uint32_t id, char *text, size_t size)
{
    char path[PATH_BYTES];
    char data[ALR_MAX_COMMAND_TEXT_BYTES + 4];
    (void)snprintf(path, sizeof path, "/proc/%" PRIu32 "/cmdline", id); /* It always fits. */
    size_t length = read_file(path, data, sizeof data);
    while (length > 0 && data[length - 1] == '\0') {
        length--;
    }
    for (size_t i = 0; i < length; i++) {
        if (data[i] == '\0') {
            data[i] = ' ';
        }
    }
    copy_text(text, size, data);
}

static bool read_process(uint32_t id, struct alr_process_info *process)
{
    static struct process_state state;
    const long page = sysconf(_SC_PAGESIZE);
    const long ticks = sysconf(_SC_CLK_TCK);
    if (!read_state(id, &state)) {
        return false;
    }
    process->id = id;
    process->parent = (uint32_t)state.fields[FIELD_PARENT];
    process->memory = page > 0 ? state.fields[FIELD_MEMORY] * (uint64_t)page : ALR_SYSTEM_UNKNOWN;
    process->cpu_seconds =
        ticks > 0 ? (state.fields[FIELD_USER_TIME] + state.fields[FIELD_SYSTEM_TIME]) / (uint64_t)ticks
                  : ALR_SYSTEM_UNKNOWN;
    copy_text(process->name, sizeof process->name, state.name);
    read_user(id, process->user, sizeof process->user);
    read_command(id, process->command, sizeof process->command);
    return true;
}

bool alr_system_next_process(struct alr_process_info *process, struct alr_system_error *error)
{
    static DIR *folder;
    if (folder == NULL) {
        folder = opendir("/proc");
    }
    if (folder == NULL) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "The folder /proc cannot be read (error %d).", errno);
        return false;
    }
    /* NOLINTNEXTLINE(concurrency-mt-unsafe) */
    for (const struct dirent *item = readdir(folder); item != NULL; item = readdir(folder)) {
        if (isdigit((unsigned char)item->d_name[0]) &&
            read_process((uint32_t)strtoul(item->d_name, NULL, DECIMAL), process)) {
            return true;
        }
    }
    (void)closedir(folder); /* It was only for reading. */
    folder = NULL;
    return false;
}

/* The same number can belong to a new process after the end of the old one. */
static bool still_runs(uint32_t id, uint64_t start)
{
    static struct process_state state;
    return read_state(id, &state) && state.fields[FIELD_START] == start;
}

static bool ends_in_time(uint32_t id, uint64_t start)
{
    const uint64_t limit = alr_platform_now_ms() + ALR_STOP_PROCESS_MS;
    bool runs = still_runs(id, start);
    while (runs && alr_platform_now_ms() < limit) {
        alr_platform_sleep_ms(STOP_POLL_MS);
        runs = still_runs(id, start);
    }
    return !runs;
}

static void explain_signal(uint32_t id, const char *name, int number, struct alr_system_error *error)
{
    if (number == ESRCH) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "No process has the number %" PRIu32 ".", id);
    } else if (number == EPERM) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text,
                       "The permission to stop process %" PRIu32 " is missing: %s", id, name);
    } else {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "Linux cannot stop process %" PRIu32 " (error %d).", id,
                       number);
    }
}

bool alr_system_stop_process(uint32_t id, struct alr_process_info *process, struct alr_system_error *error)
{
    static struct process_state state;
    static const int signals[] = {SIGTERM, SIGKILL};
    assert(id > 0 && id <= ALR_MAX_PROCESS_ID);
    if (!read_state(id, &state) || !read_process(id, process)) {
        explain_signal(id, "", ESRCH, error);
        return false;
    }
    const uint64_t start = state.fields[FIELD_START];
    /* Signal 0 only checks the permission. */
    if (kill((pid_t)id, 0) != 0) {
        explain_signal(id, process->name, errno, error);
        return false;
    }
    if (id == 1) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text,
                       "Process 1 starts all other processes of the system. It cannot be stopped.");
        return false;
    }
    for (size_t i = 0; i < sizeof signals / sizeof signals[0]; i++) {
        if (still_runs(id, start) && kill((pid_t)id, signals[i]) != 0 && errno != ESRCH) {
            explain_signal(id, process->name, errno, error);
            return false;
        }
        if (ends_in_time(id, start)) {
            return true;
        }
    }
    /* A text that is too long is cut. */
    (void)snprintf(error->text, sizeof error->text,
                   "Process %" PRIu32 " did not end. It possibly waits for a device: %s", id, process->name);
    return false;
}
