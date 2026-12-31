#include "target/system_helper.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/program.h"
#include "platform/system.h"

/* The large structures are static, because each one is in use one time only. stdout is checked at the
 * end: after a failed write, ferror stays true. */

/* A tab or a line end in a value would look like a new field or line. */
static void put_text(const char *text, char end)
{
    if (text[0] == '\0') {
        (void)putchar('-');
    }
    for (size_t i = 0; text[i] != '\0'; i++) {
        const unsigned char byte = (unsigned char)text[i];
        (void)putchar(byte < ' ' || byte == 0x7F ? ' ' : byte);
    }
    (void)putchar(end);
}

static void put_number(uint64_t number, char end)
{
    if (number == ALR_SYSTEM_UNKNOWN) {
        (void)printf("-%c", end);
    } else {
        (void)printf("%" PRIu64 "%c", number, end);
    }
}

static int fail(const char *text)
{
    (void)fputs(text, stderr); /* The exit code reports the error too. */
    return EXIT_FAILURE;
}

/* An empty text is not an error. */
static int finish(const struct alr_system_error *error)
{
    if (error->text[0] != '\0') {
        return fail(error->text);
    }
    return fflush(stdout) == 0 && ferror(stdout) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int print_info(void)
{
    static struct alr_system_info info;
    static struct alr_disk_info disk;
    static struct alr_address_info address;
    struct alr_system_error error = {""};
    alr_system_info(&info);
    (void)printf("name\tvalue\nhost\t");
    put_text(info.host, '\n');
    (void)printf("system\t%s\nversion\t", info.system);
    put_text(info.version, '\n');
    (void)printf("architecture\t%s\nprocessor\t", info.architecture);
    put_text(info.processor, '\n');
    (void)printf("processors\t");
    put_number(info.processors, '\n');
    (void)printf("memory_bytes\t");
    put_number(info.memory, '\n');
    (void)printf("memory_free_bytes\t");
    put_number(info.memory_free, '\n');
    (void)printf("uptime_seconds\t");
    put_number(info.uptime_seconds, '\n');
    (void)printf("\npath\ttype\tsize_bytes\tfree_bytes\n");
    while (alr_system_next_disk(&disk)) {
        put_text(disk.path, '\t');
        put_text(disk.type, '\t');
        put_number(disk.size, '\t');
        put_number(disk.free, '\n');
    }
    (void)printf("\nnetwork\taddress\n");
    while (alr_system_next_address(&address, &error)) {
        put_text(address.network, '\t');
        put_text(address.address, '\n');
    }
    return finish(&error);
}

static int print_processes(void)
{
    static struct alr_process_info process;
    struct alr_system_error error = {""};
    (void)printf("id\tparent\tuser\tmemory_bytes\tcpu_seconds\tname\tcommand\n");
    while (alr_system_next_process(&process, &error)) {
        put_number(process.id, '\t');
        put_number(process.parent, '\t');
        put_text(process.user, '\t');
        put_number(process.memory, '\t');
        put_number(process.cpu_seconds, '\t');
        put_text(process.name, '\t');
        put_text(process.command, '\n');
    }
    return finish(&error);
}

static void print_service_names(void)
{
    (void)printf("name\tstate\tstart\tprocess\ttitle\n");
}

static void print_service(const struct alr_service_info *service)
{
    put_text(service->name, '\t');
    (void)printf("%s\t%s\t", service->state, service->start);
    put_number(service->process == 0 ? ALR_SYSTEM_UNKNOWN : service->process, '\t');
    put_text(service->title, '\n');
}

static int print_services(void)
{
    static struct alr_service_info service;
    struct alr_system_error error = {""};
    bool more = alr_system_next_service(&service, &error);
    if (more) {
        print_service_names();
    }
    while (more) {
        print_service(&service);
        more = alr_system_next_service(&service, &error);
    }
    return finish(&error);
}

static int stop_process(const char *number)
{
    static struct alr_process_info process;
    struct alr_system_error error = {""};
    uint32_t id = 0;
    if (!alr_parse_number(number, 1, ALR_MAX_PROCESS_ID, &id)) {
        return fail("The number of the process is wrong.");
    }
    if (alr_system_stop_process(id, &process, &error)) {
        (void)printf("stopped process %" PRIu32 " (", id);
        put_text(process.name, ')');
        (void)putchar('\n');
    }
    return finish(&error);
}

static int change_service(const char *word, const char *name, uint32_t target)
{
    static struct alr_service_info service;
    struct alr_system_error error = {""};
    const enum alr_service_action action = strcmp(word, "start") == 0  ? ALR_SERVICE_START
                                           : strcmp(word, "stop") == 0 ? ALR_SERVICE_STOP
                                                                       : ALR_SERVICE_RESTART;
    if (alr_system_change_service(action, name, target, &service, &error)) {
        print_service_names();
        print_service(&service);
    }
    return finish(&error);
}

int alr_system_helper(const struct alr_arguments *arguments)
{
    const char *const *values = arguments->values;
    uint32_t target = 0;
    if (arguments->count < 4 || arguments->count > 5 ||
        !alr_parse_number(values[2], 1, UINT32_MAX - 1, &target)) {
        return fail("The arguments of the helper are wrong.");
    }
    const char *word = values[3];
    if (arguments->count == 5) {
        return strcmp(word, "stop-process") == 0 ? stop_process(values[4])
                                                 : change_service(word, values[4], target);
    }
    if (strcmp(word, "info") == 0) {
        return print_info();
    }
    return strcmp(word, "processes") == 0 ? print_processes() : print_services();
}
