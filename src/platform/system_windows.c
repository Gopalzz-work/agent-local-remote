#include "platform/system.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "platform/windows_common.h"

#include <iphlpapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <ws2tcpip.h>

#include "platform/platform.h"

enum {
    TEXT_CHARS = 512,
    DRIVE_CHARS = 26 * 4 + 1,
    ADDRESS_BYTES = 65536,
    /* A command line has 32767 characters at most. The structure before it is small. */
    COMMAND_BYTES = 66560,
    CACHED_USERS = 16,
    FIRST_BUILD_OF_WINDOWS_11 = 22000,
    TICKS_PER_SECOND = 10000000,
    /* Windows 8.1 and later. The Windows headers do not have this value. */
    COMMAND_LINE_INFORMATION = 60
};

#define VERSION_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
#define PROCESSOR_KEY L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"

union user {
    TOKEN_USER user;
    BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
};

/* The search for the name of an account can be slow. */
struct cached_user {
    union user user;
    char name[ALR_MAX_SYSTEM_TEXT_BYTES];
};

/* System data. */

static void read_text(const wchar_t *key, const wchar_t *name, char *text, size_t size)
{
    wchar_t wide[TEXT_CHARS];
    DWORD bytes = sizeof wide;
    text[0] = '\0';
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, NULL, wide, &bytes) == ERROR_SUCCESS) {
        alr_windows_text(wide, text, size);
    }
}

static void read_version(char *text, size_t size)
{
    char product[TEXT_CHARS / 4];
    char release[TEXT_CHARS / 8];
    char build[TEXT_CHARS / 8];
    DWORD number = 0;
    DWORD update = 0;
    DWORD bytes = sizeof update;
    read_text(VERSION_KEY, L"ProductName", product, sizeof product);
    read_text(VERSION_KEY, L"DisplayVersion", release, sizeof release);
    read_text(VERSION_KEY, L"CurrentBuildNumber", build, sizeof build);
    /* Without this value, the number is 0. */
    (void)RegGetValueW(HKEY_LOCAL_MACHINE, VERSION_KEY, L"UBR", RRF_RT_REG_DWORD, NULL, &update, &bytes);
    for (size_t i = 0; build[i] >= '0' && build[i] <= '9' && i < 6; i++) {
        number = (number * 10) + (DWORD)(build[i] - '0');
    }
    /* Windows 11 still has the old name in this value. */
    char *old = strstr(product, "Windows 10");
    if (old != NULL && number >= FIRST_BUILD_OF_WINDOWS_11) {
        old[strlen("Windows 1")] = '1';
    }
    /* All parts are short enough. */
    (void)snprintf(text, size, "%s%s%s (10.0.%s.%lu)", product, release[0] == '\0' ? "" : " ", release, build,
                   update);
}

static const char *architecture(void)
{
    SYSTEM_INFO system;
    GetNativeSystemInfo(&system);
    switch (system.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64:
        return "x64";
    case PROCESSOR_ARCHITECTURE_ARM64:
        return "arm64";
    default:
        return "other";
    }
}

void alr_system_info(struct alr_system_info *info)
{
    wchar_t host[TEXT_CHARS];
    DWORD length = TEXT_CHARS;
    MEMORYSTATUSEX memory = {.dwLength = sizeof memory};
    const bool known = GlobalMemoryStatusEx(&memory) != 0;
    const DWORD processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    *info = (struct alr_system_info){.system = "windows", .architecture = architecture()};
    if (GetComputerNameExW(ComputerNameDnsHostname, host, &length)) {
        alr_windows_text(host, info->host, sizeof info->host);
    }
    read_version(info->version, sizeof info->version);
    read_text(PROCESSOR_KEY, L"ProcessorNameString", info->processor, sizeof info->processor);
    size_t end = strlen(info->processor);
    while (end > 0 && info->processor[end - 1] == ' ') { /* Some processors fill the name with spaces. */
        end--;
    }
    info->processor[end] = '\0';
    info->processors = processors == 0 ? ALR_SYSTEM_UNKNOWN : processors;
    info->memory = known ? memory.ullTotalPhys : ALR_SYSTEM_UNKNOWN;
    info->memory_free = known ? memory.ullAvailPhys : ALR_SYSTEM_UNKNOWN;
    info->uptime_seconds = GetTickCount64() / 1000;
}

bool alr_system_next_disk(struct alr_disk_info *disk)
{
    static wchar_t drives[DRIVE_CHARS];
    static const wchar_t *next;
    wchar_t type[TEXT_CHARS];
    ULARGE_INTEGER available;
    ULARGE_INTEGER size;
    if (next == NULL) {
        const DWORD length = GetLogicalDriveStringsW(DRIVE_CHARS - 1, drives);
        next = drives;
        if (length == 0 || length >= DRIVE_CHARS) {
            drives[0] = L'\0';
        }
        /* An empty card reader must give an error, and not a window. */
        (void)SetErrorMode(SEM_FAILCRITICALERRORS); /* It returns the old mode. */
    }
    while (*next != L'\0') {
        const wchar_t *drive = next;
        const UINT kind = GetDriveTypeW(drive);
        next += wcslen(next) + 1;
        if ((kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE || kind == DRIVE_RAMDISK) &&
            GetDiskFreeSpaceExW(drive, &available, &size, NULL)) {
            alr_windows_text(drive, disk->path, sizeof disk->path);
            disk->type[0] = '\0';
            if (GetVolumeInformationW(drive, NULL, 0, NULL, NULL, NULL, type, TEXT_CHARS)) {
                alr_windows_text(type, disk->type, sizeof disk->type);
            }
            disk->size = size.QuadPart;
            disk->free = available.QuadPart;
            return true;
        }
    }
    next = NULL;
    return false;
}

/* Addresses. */

static bool read_address(const IP_ADAPTER_ADDRESSES *adapter, const IP_ADAPTER_UNICAST_ADDRESS *item,
                         struct alr_address_info *address)
{
    char text[INET6_ADDRSTRLEN];
    const SOCKADDR *own = item->Address.lpSockaddr;
    const void *bytes = NULL;
    if (own->sa_family == AF_INET) {
        bytes = &((const SOCKADDR_IN *)(const void *)own)->sin_addr;
    } else if (own->sa_family == AF_INET6) {
        const IN6_ADDR *long_address = &((const SOCKADDR_IN6 *)(const void *)own)->sin6_addr;
        bytes = IN6_IS_ADDR_LINKLOCAL(long_address) ? NULL : long_address;
    }
    if (bytes == NULL || inet_ntop(own->sa_family, bytes, text, sizeof text) == NULL) {
        return false;
    }
    alr_windows_text(adapter->FriendlyName, address->network, sizeof address->network);
    (void)snprintf(address->address, sizeof address->address, "%s/%u", text,
                   (unsigned)item->OnLinkPrefixLength); /* It always fits. */
    return true;
}

bool alr_system_next_address(struct alr_address_info *address, struct alr_system_error *error)
{
    static union {
        IP_ADAPTER_ADDRESSES first;
        BYTE bytes[ADDRESS_BYTES];
    } memory;
    static const IP_ADAPTER_ADDRESSES *adapter;
    static const IP_ADAPTER_UNICAST_ADDRESS *next;
    if (adapter == NULL) {
        ULONG size = sizeof memory;
        const ULONG result = GetAdaptersAddresses(
            AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL,
            &memory.first, &size);
        if (result != ERROR_SUCCESS) {
            if (result != ERROR_NO_DATA) {
                /* A text that is too long is cut. */
                (void)snprintf(error->text, sizeof error->text,
                               "Windows does not give the network addresses (error %lu).", result);
            }
            return false;
        }
        adapter = &memory.first;
        next = adapter->FirstUnicastAddress;
    }
    while (adapter != NULL) {
        const bool useful = adapter->OperStatus == IfOperStatusUp && adapter->IfType != IF_TYPE_SOFTWARE_LOOPBACK;
        while (useful && next != NULL) {
            const IP_ADAPTER_UNICAST_ADDRESS *item = next;
            next = next->Next;
            if (read_address(adapter, item, address)) {
                return true;
            }
        }
        adapter = adapter->Next;
        next = adapter == NULL ? NULL : adapter->FirstUnicastAddress;
    }
    return false;
}

/* Processes. */

static void find_name(PSID sid, char *text, size_t size)
{
    wchar_t name[TEXT_CHARS / 2];
    wchar_t domain[TEXT_CHARS / 2];
    wchar_t both[TEXT_CHARS];
    DWORD name_length = TEXT_CHARS / 2;
    DWORD domain_length = TEXT_CHARS / 2;
    SID_NAME_USE use = SidTypeUnknown;
    text[0] = '\0';
    if (LookupAccountSidW(NULL, sid, name, &name_length, domain, &domain_length, &use) &&
        swprintf(both, TEXT_CHARS, L"%ls%ls%ls", domain, domain[0] == L'\0' ? L"" : L"\\", name) > 0) {
        alr_windows_text(both, text, size);
    }
}

static void read_user(HANDLE process, char *text, size_t size)
{
    static struct cached_user cache[CACHED_USERS];
    static size_t used;
    union user user;
    HANDLE token = NULL;
    DWORD length = 0;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) {
        return;
    }
    const bool known = GetTokenInformation(token, TokenUser, &user, sizeof user, &length) != 0;
    (void)CloseHandle(token); /* The handle was only for reading. */
    if (!known) {
        return;
    }
    for (size_t i = 0; i < used; i++) {
        if (EqualSid(cache[i].user.user.User.Sid, user.user.User.Sid)) {
            (void)snprintf(text, size, "%s", cache[i].name); /* Both have the same size. */
            return;
        }
    }
    find_name(user.user.User.Sid, text, size);
    if (used < CACHED_USERS) {
        struct cached_user *entry = &cache[used];
        /* The SID needs a new place, because the structure has a pointer to it. */
        entry->user.user.User.Sid = entry->user.bytes + sizeof(TOKEN_USER);
        if (CopySid(SECURITY_MAX_SID_SIZE, entry->user.user.User.Sid, user.user.User.Sid)) {
            (void)snprintf(entry->name, sizeof entry->name, "%s", text); /* Both have the same size. */
            used++;
        }
    }
}

static void read_command(HANDLE process, char *text, size_t size)
{
    static union {
        UNICODE_STRING text;
        BYTE bytes[COMMAND_BYTES];
    } memory;
    static wchar_t wide[ALR_MAX_COMMAND_TEXT_BYTES];
    ULONG length = 0;
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): the header has only some values. */
    const PROCESSINFOCLASS kind = (PROCESSINFOCLASS)COMMAND_LINE_INFORMATION;
    if (NT_SUCCESS(NtQueryInformationProcess(process, kind, &memory, sizeof memory, &length)) &&
        memory.text.Length > 0) {
        const size_t count = memory.text.Length / sizeof(wchar_t);
        const size_t kept = count < ALR_MAX_COMMAND_TEXT_BYTES ? count : ALR_MAX_COMMAND_TEXT_BYTES - 1;
        (void)wmemcpy(wide, memory.text.Buffer, kept); /* It returns only its first argument. */
        wide[kept] = L'\0';
        alr_windows_text(wide, text, size);
        return;
    }
    DWORD path_length = ALR_MAX_COMMAND_TEXT_BYTES;
    if (QueryFullProcessImageNameW(process, 0, wide, &path_length)) {
        alr_windows_text(wide, text, size);
    }
}

static uint64_t ticks_of(FILETIME time)
{
    return ((uint64_t)time.dwHighDateTime << 32U) | time.dwLowDateTime;
}

/* Without the right to open the process, only its number, its parent and its name are known. */
static void read_process(const PROCESSENTRY32W *entry, struct alr_process_info *process)
{
    PROCESS_MEMORY_COUNTERS memory = {.cb = sizeof memory};
    FILETIME created;
    FILETIME ended;
    FILETIME kernel;
    FILETIME user;
    process->id = entry->th32ProcessID;
    process->parent = entry->th32ParentProcessID;
    process->user[0] = '\0';
    process->memory = ALR_SYSTEM_UNKNOWN;
    process->cpu_seconds = ALR_SYSTEM_UNKNOWN;
    process->command[0] = '\0';
    alr_windows_text(entry->szExeFile, process->name, sizeof process->name);
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry->th32ProcessID);
    if (handle == NULL) {
        return;
    }
    if (K32GetProcessMemoryInfo(handle, &memory, sizeof memory)) {
        process->memory = memory.WorkingSetSize;
    }
    if (GetProcessTimes(handle, &created, &ended, &kernel, &user)) {
        process->cpu_seconds = (ticks_of(kernel) + ticks_of(user)) / TICKS_PER_SECOND;
    }
    read_user(handle, process->user, sizeof process->user);
    read_command(handle, process->command, sizeof process->command);
    (void)CloseHandle(handle); /* The handle was only for reading. */
}

bool alr_system_next_process(struct alr_process_info *process, struct alr_system_error *error)
{
    static HANDLE list;
    static PROCESSENTRY32W entry;
    BOOL more = FALSE;
    if (list == NULL) {
        list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (list == INVALID_HANDLE_VALUE) {
            /* A text that is too long is cut. */
            (void)snprintf(error->text, sizeof error->text, "Windows does not give the processes (error %lu).",
                           GetLastError());
            list = NULL;
            return false;
        }
        entry.dwSize = sizeof entry;
        more = Process32FirstW(list, &entry);
    } else {
        more = Process32NextW(list, &entry);
    }
    while (more && entry.th32ProcessID == 0) { /* This one is the free time of the processors. */
        more = Process32NextW(list, &entry);
    }
    if (more) {
        read_process(&entry, process);
        return true;
    }
    (void)CloseHandle(list); /* The handle was only for reading. */
    list = NULL;
    return false;
}

static bool find_process(uint32_t id, struct alr_process_info *process)
{
    struct alr_system_error ignored = {""};
    bool found = false;
    while (alr_system_next_process(process, &ignored)) {
        if (process->id == id) {
            found = true;
            break;
        }
    }
    return found;
}

static void explain(uint32_t id, const char *name, DWORD number, struct alr_system_error *error)
{
    if (number == ERROR_INVALID_PARAMETER) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "No process has the number %" PRIu32 ".", id);
    } else if (number == ERROR_ACCESS_DENIED) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text,
                       "The permission to stop process %" PRIu32 " is missing: %s", id, name);
    } else {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text, "Windows cannot stop process %" PRIu32 " (error %lu).",
                       id, number);
    }
}

static bool end_process(HANDLE handle, uint32_t id, const char *name, struct alr_system_error *error)
{
    BOOL critical = FALSE;
    if (IsProcessCritical(handle, &critical) && critical) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text,
                       "Windows stops if process %" PRIu32 " ends. It cannot be stopped: %s", id, name);
        return false;
    }
    if (!TerminateProcess(handle, 1)) {
        const DWORD number = GetLastError();
        /* A process that already ends gives the same error as a missing right. */
        if (WaitForSingleObject(handle, 0) != WAIT_OBJECT_0) {
            explain(id, name, number, error);
            return false;
        }
    }
    if (WaitForSingleObject(handle, ALR_STOP_PROCESS_MS) != WAIT_OBJECT_0) {
        /* A text that is too long is cut. */
        (void)snprintf(error->text, sizeof error->text,
                       "Process %" PRIu32 " did not end. It possibly waits for a device: %s", id, name);
        return false;
    }
    return true;
}

bool alr_system_stop_process(uint32_t id, struct alr_process_info *process, struct alr_system_error *error)
{
    assert(id > 0 && id <= ALR_MAX_PROCESS_ID);
    /* Before the search: with an open handle, no new process gets the same number. */
    HANDLE handle = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, id);
    const DWORD number = GetLastError();
    /* Windows also accepts the three numbers after the number of a process. */
    const bool found = find_process(id, process);
    if (handle == NULL || !found) {
        explain(id, found ? process->name : "", found ? number : ERROR_INVALID_PARAMETER, error);
        if (handle != NULL) {
            (void)CloseHandle(handle); /* It was not in use. */
        }
        return false;
    }
    const bool good = end_process(handle, id, process->name, error);
    (void)CloseHandle(handle); /* The process ended, or the error text tells it. */
    return good;
}
