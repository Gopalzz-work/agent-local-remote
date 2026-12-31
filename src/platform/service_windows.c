#include "platform/service.h"

#include "platform/windows_common.h"

/* The manager accepts each name for a process with only one service. */
static wchar_t service_name[] = L"alr";

static HANDLE connected;
static SERVICE_STATUS_HANDLE service; /* NULL: this process is not a service. */

static void report(DWORD state, DWORD error)
{
    SERVICE_STATUS status = {.dwServiceType = SERVICE_WIN32_OWN_PROCESS,
                             .dwCurrentState = state,
                             .dwWin32ExitCode = error == 0 ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR,
                             .dwServiceSpecificExitCode = error};
    if (state == SERVICE_RUNNING) {
        status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    }
    if (service != NULL) {
        (void)SetServiceStatus(service, &status); /* The manager finds the end of the process too. */
    }
}

static DWORD WINAPI on_control(DWORD control, DWORD type, void *data, void *context)
{
    (void)type;
    (void)data;
    (void)context;
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        alr_windows_end_successor();
        report(SERVICE_STOPPED, 0); /* It ends the dispatcher. */
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

static void WINAPI on_start(DWORD count, wchar_t **arguments)
{
    (void)count;
    (void)arguments;
    service = RegisterServiceCtrlHandlerExW(service_name, on_control, NULL);
    report(SERVICE_START_PENDING, 0);
    (void)SetEvent(connected); /* If it fails, alr_service_open never returns, and the start has a time limit. */
}

/* The main thread runs the event loop. A stop can come at each time: each state file changes in one step,
 * and Windows stops the commands together with this process. */
static DWORD WINAPI dispatch(void *parameter)
{
    static const SERVICE_TABLE_ENTRYW table[] = {{service_name, on_start}, {NULL, NULL}};
    (void)parameter;
    if (StartServiceCtrlDispatcherW(table)) {
        ExitProcess(0);
    }
    return 1;
}

bool alr_service_open(void)
{
    connected = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE thread = connected == NULL ? NULL : CreateThread(NULL, 0, dispatch, NULL, 0, NULL);
    if (thread == NULL) {
        return false;
    }
    /* The thread ends only if there is no service manager. */
    const HANDLE events[] = {connected, thread};
    const DWORD first = WaitForMultipleObjects(2, events, FALSE, INFINITE);
    (void)CloseHandle(thread); /* The thread continues. */
    return first == WAIT_OBJECT_0 && service != NULL;
}

void alr_service_ready(void)
{
    report(SERVICE_RUNNING, 0);
}

void alr_service_failed(void)
{
    report(SERVICE_STOPPED, 1);
}
