#include "platform/system.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "platform/windows_common.h"

#include <winsvc.h>

#include "platform/platform.h"

/* 256 KB and 8 KB are the largest sizes that Windows permits for these calls. */
enum { LIST_BYTES = 262144, CONFIG_BYTES = 8192, DEPENDENT_BYTES = 65536, POLL_MS = 50 };

/* An open service that a person wants to change. */
struct change {
    const char *name;
    SC_HANDLE service;
    SERVICE_STATUS_PROCESS status;
    struct alr_system_error *error;
};

static const char *state_of(DWORD state)
{
    switch (state) {
    case SERVICE_RUNNING:
        return "running";
    case SERVICE_START_PENDING:
    case SERVICE_CONTINUE_PENDING:
        return "starting";
    case SERVICE_STOP_PENDING:
        return "stopping";
    case SERVICE_PAUSED:
    case SERVICE_PAUSE_PENDING:
        return "paused";
    default:
        return "stopped";
    }
}

static const char *start_of(DWORD start)
{
    switch (start) {
    case SERVICE_DEMAND_START:
        return "manual";
    case SERVICE_DISABLED:
        return "disabled";
    default:
        return "automatic";
    }
}

/* Reads the start and the title. */
static void read_config(SC_HANDLE service, struct alr_service_info *info)
{
    static union {
        QUERY_SERVICE_CONFIGW config;
        BYTE bytes[CONFIG_BYTES];
    } memory;
    DWORD needed = 0;
    if (QueryServiceConfigW(service, &memory.config, sizeof memory, &needed)) {
        info->start = start_of(memory.config.dwStartType);
        alr_windows_text(memory.config.lpDisplayName, info->title, sizeof info->title);
    }
}

/* The list. */

static bool list_failed(struct alr_system_error *error)
{
    const DWORD number = GetLastError();
    /* A text that is too long is cut. */
    (void)snprintf(error->text, sizeof error->text,
                   number == ERROR_ACCESS_DENIED ? "The permission to list the services is missing (error %lu)."
                                                 : "Windows does not give the services (error %lu).",
                   number);
    return false;
}

static void read_service(SC_HANDLE manager, const ENUM_SERVICE_STATUS_PROCESSW *entry,
                         struct alr_service_info *info)
{
    *info = (struct alr_service_info){.state = state_of(entry->ServiceStatusProcess.dwCurrentState),
                                      .start = "-",
                                      .process = entry->ServiceStatusProcess.dwProcessId};
    alr_windows_text(entry->lpServiceName, info->name, sizeof info->name);
    alr_windows_text(entry->lpDisplayName, info->title, sizeof info->title);
    /* Without this right, the start is not known. */
    SC_HANDLE service = OpenServiceW(manager, entry->lpServiceName, SERVICE_QUERY_CONFIG);
    if (service != NULL) {
        read_config(service, info);
        (void)CloseServiceHandle(service); /* The handle was only for reading. */
    }
}

bool alr_system_next_service(struct alr_service_info *service, struct alr_system_error *error)
{
    static union {
        ENUM_SERVICE_STATUS_PROCESSW entries[1];
        BYTE bytes[LIST_BYTES];
    } memory;
    static SC_HANDLE manager;
    static DWORD count;
    static DWORD next;
    static DWORD position;
    static bool last;
    if (manager == NULL) {
        manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
        if (manager == NULL) {
            return list_failed(error);
        }
        count = 0;
        next = 0;
        position = 0;
        last = false;
    }
    while (next >= count && !last) {
        DWORD needed = 0;
        next = 0;
        last = EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                     memory.bytes, sizeof memory, &needed, &count, &position, NULL) != 0;
        if (!last && (GetLastError() != ERROR_MORE_DATA || count == 0)) {
            return list_failed(error);
        }
    }
    if (next < count) {
        const ENUM_SERVICE_STATUS_PROCESSW *entries = (const ENUM_SERVICE_STATUS_PROCESSW *)(const void *)memory.bytes;
        read_service(manager, &entries[next], service);
        next++;
        return true;
    }
    (void)CloseServiceHandle(manager); /* The handle was only for reading. */
    manager = NULL;
    return false;
}

/* The change of one service. */

static bool change_failed(const struct change *change, const char *word, DWORD number)
{
    char *text = change->error->text;
    const size_t size = sizeof change->error->text;
    /* A name that is too long is cut. */
    switch (number) {
    case ERROR_ACCESS_DENIED:
        (void)snprintf(text, size, "The permission to %s the service %s is missing.", word, change->name);
        break;
    case ERROR_SERVICE_DOES_NOT_EXIST:
    case ERROR_INVALID_NAME:
        (void)snprintf(text, size, "There is no service with the name %s.", change->name);
        break;
    case ERROR_SERVICE_DISABLED:
        (void)snprintf(text, size, "The service %s is disabled, or it has no device.", change->name);
        break;
    case ERROR_INVALID_SERVICE_CONTROL:
    case ERROR_SERVICE_CANNOT_ACCEPT_CTRL:
        (void)snprintf(text, size, "The service %s does not accept a stop at this time.", change->name);
        break;
    default:
        (void)snprintf(text, size, "Windows cannot %s the service %s (error %lu).", word, change->name, number);
        break;
    }
    return false;
}

static bool read_status(struct change *change, const char *word)
{
    DWORD needed = 0;
    return QueryServiceStatusEx(change->service, SC_STATUS_PROCESS_INFO, (BYTE *)&change->status,
                                sizeof change->status, &needed) != 0 ||
           change_failed(change, word, GetLastError());
}

/* Waits while the service has the state <pending>. */
static bool wait_for(struct change *change, const char *word, DWORD pending, DWORD wanted)
{
    const uint64_t limit = alr_platform_now_ms() + ALR_CHANGE_SERVICE_MS;
    if (!read_status(change, word)) {
        return false;
    }
    while (change->status.dwCurrentState == pending && alr_platform_now_ms() < limit) {
        alr_platform_sleep_ms(POLL_MS);
        if (!read_status(change, word)) {
            return false;
        }
    }
    if (change->status.dwCurrentState == wanted) {
        return true;
    }
    if (change->status.dwCurrentState == pending) {
        /* A text that is too long is cut. */
        (void)snprintf(change->error->text, sizeof change->error->text,
                       "The service %s did not %s in 60 seconds.", change->name, word);
        return false;
    }
    /* A text that is too long is cut. */
    (void)snprintf(change->error->text, sizeof change->error->text,
                   "The service %s did not %s. Its state is %s, and its exit code is %lu.", change->name, word,
                   state_of(change->status.dwCurrentState), change->status.dwWin32ExitCode);
    return false;
}

static bool start(struct change *change, const char *word)
{
    if (!StartServiceW(change->service, 0, NULL)) {
        const DWORD number = GetLastError();
        if (number != ERROR_SERVICE_ALREADY_RUNNING) {
            return change_failed(change, word, number);
        }
    }
    return wait_for(change, word, SERVICE_START_PENDING, SERVICE_RUNNING);
}

/* A stop of other services is not what the agent asked for. So it gets their names. */
static bool dependents_run(const struct change *change)
{
    static union {
        ENUM_SERVICE_STATUSW entries[1];
        BYTE bytes[DEPENDENT_BYTES];
    } memory;
    char name[ALR_MAX_SYSTEM_TEXT_BYTES];
    char *text = change->error->text;
    const size_t size = sizeof change->error->text;
    DWORD needed = 0;
    DWORD count = 0;
    const bool complete = EnumDependentServicesW(change->service, SERVICE_ACTIVE, memory.entries, sizeof memory,
                                                 &needed, &count) != 0;
    if (complete && count == 0) {
        return false;
    }
    int used = snprintf(text, size, "Other services need %s. Stop them first:", change->name);
    const ENUM_SERVICE_STATUSW *entries = (const ENUM_SERVICE_STATUSW *)(const void *)memory.bytes;
    for (DWORD i = 0; i < count && used > 0 && (size_t)used < size; i++) {
        alr_windows_text(entries[i].lpServiceName, name, sizeof name);
        const int added = snprintf(text + used, size - (size_t)used, " %s", name);
        used = added < 0 ? added : used + added;
    }
    return true;
}

static bool stop(struct change *change, const char *word)
{
    SERVICE_STATUS status;
    if (dependents_run(change)) {
        return false;
    }
    if (!ControlService(change->service, SERVICE_CONTROL_STOP, &status)) {
        const DWORD number = GetLastError();
        const bool pending = number == ERROR_SERVICE_CANNOT_ACCEPT_CTRL && read_status(change, word) &&
                             change->status.dwCurrentState == SERVICE_STOP_PENDING;
        if (number != ERROR_SERVICE_NOT_ACTIVE && !pending) {
            return change_failed(change, word, number);
        }
    }
    return wait_for(change, word, SERVICE_STOP_PENDING, SERVICE_STOPPED);
}

static bool run_action(struct change *change, enum alr_service_action action, uint32_t protected_process)
{
    if (action == ALR_SERVICE_START) {
        return start(change, "start");
    }
    const char *word = action == ALR_SERVICE_STOP ? "stop" : "restart";
    if (!read_status(change, word)) {
        return false;
    }
    if (change->status.dwProcessId == protected_process) {
        /* A text that is too long is cut. */
        (void)snprintf(change->error->text, sizeof change->error->text,
                       "This service is the Target Tool. Without it, alr has no access to the Target.");
        return false;
    }
    return stop(change, word) && (action == ALR_SERVICE_STOP || start(change, word));
}

bool alr_system_change_service(enum alr_service_action action, const char *name, uint32_t protected_process,
                               struct alr_service_info *service, struct alr_system_error *error)
{
    wchar_t wide[ALR_MAX_SERVICE_NAME_BYTES];
    const char *word = action == ALR_SERVICE_START ? "start" : action == ALR_SERVICE_STOP ? "stop" : "restart";
    struct change change = {.name = name, .error = error};
    DWORD rights = SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG;
    assert(protected_process > 0);
    rights |= action == ALR_SERVICE_STOP ? 0U : SERVICE_START;
    rights |= action == ALR_SERVICE_START ? 0U : SERVICE_STOP | SERVICE_ENUMERATE_DEPENDENTS;
    if (!alr_windows_wide(name, wide, ALR_MAX_SERVICE_NAME_BYTES)) {
        return change_failed(&change, word, ERROR_INVALID_NAME);
    }
    SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (manager == NULL) {
        return change_failed(&change, word, GetLastError());
    }
    change.service = OpenServiceW(manager, wide, rights);
    if (change.service == NULL) {
        (void)change_failed(&change, word, GetLastError()); /* It always returns false. */
        (void)CloseServiceHandle(manager);                  /* The handle was only for reading. */
        return false;
    }
    const bool good = run_action(&change, action, protected_process);
    if (good) {
        *service = (struct alr_service_info){.state = state_of(change.status.dwCurrentState),
                                             .start = "-",
                                             .process = change.status.dwProcessId};
        (void)snprintf(service->name, sizeof service->name, "%s", name); /* It always fits. */
        read_config(change.service, service);
    }
    (void)CloseServiceHandle(change.service); /* The change is complete, or the error text tells it. */
    (void)CloseServiceHandle(manager);
    return good;
}
