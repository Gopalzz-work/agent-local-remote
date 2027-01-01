#include "platform/account.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "platform/platform.h"
#include "platform/windows_account.h"

#include <ntsecapi.h>
#include <sddl.h>
#include <userenv.h>
#include <wtsapi32.h>

#define ACCOUNT_VARIABLE L"ALR_ACCOUNT"

/* A user or a domain name has 256 characters at most. A SID as text has less than 190. */
enum { NAME_CHARS = 257, SID_CHARS = 192, PRIVILEGES_BYTES = 1024 };

/* The message for a logon, with its texts after it. Windows needs all in one block. */
struct logon_request {
    union {
        MSV1_0_S4U_LOGON local;
        KERB_S4U_LOGON domain;
    } message;
    wchar_t name[NAME_CHARS];
    wchar_t domain[NAME_CHARS];
};

bool alr_account_select(const char *account)
{
    wchar_t wide[SID_CHARS];
    PSID sid = NULL;
    if (!alr_windows_wide(account, wide, SID_CHARS) || !ConvertStringSidToSidW(wide, &sid)) {
        return false;
    }
    (void)LocalFree(sid); /* It fails only for a wrong pointer. */
    return SetEnvironmentVariableW(ACCOUNT_VARIABLE, wide) != 0;
}

static bool has_user(HANDLE token, PSID sid)
{
    union alr_token_user user;
    DWORD size = 0;
    return GetTokenInformation(token, TokenUser, &user, sizeof user, &size) != 0 &&
           EqualSid(user.user.User.Sid, sid) != 0;
}

/* Windows gives an administrator two tokens. The first one has only the rights of a normal user. Closes
 * <token>. Returns NULL after an error: a command with less rights would fail later with no clear reason. */
static HANDLE full_rights(HANDLE token)
{
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    TOKEN_LINKED_TOKEN linked = {.LinkedToken = NULL};
    HANDLE primary = NULL;
    DWORD size = 0;
    bool good = GetTokenInformation(token, TokenElevationType, &type, sizeof type, &size) != 0;
    if (good && type == TokenElevationTypeLimited) {
        good = GetTokenInformation(token, TokenLinkedToken, &linked, sizeof linked, &size) != 0;
    }
    if (good && !DuplicateTokenEx(linked.LinkedToken == NULL ? token : linked.LinkedToken, MAXIMUM_ALLOWED, NULL,
                                  SecurityImpersonation, TokenPrimary, &primary)) {
        primary = NULL;
    }
    const DWORD error = GetLastError();
    if (linked.LinkedToken != NULL) {
        (void)CloseHandle(linked.LinkedToken); /* The copy is complete. */
    }
    (void)CloseHandle(token); /* The copy has all rights that are necessary. */
    SetLastError(error);
    return primary;
}

/* The token of the session where the person is logged in. NULL: there is none. A session that is locked or
 * disconnected is correct too, but an active one is better. */
static HANDLE session_token(PSID sid)
{
    WTS_SESSION_INFOW *sessions = NULL;
    DWORD count = 0;
    HANDLE found = NULL;
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
        return NULL;
    }
    for (DWORD i = 0; i < count; i++) {
        HANDLE token = NULL;
        /* It fails for each session with no person, for example the one of the services. */
        if ((found != NULL && sessions[i].State != WTSActive) || !WTSQueryUserToken(sessions[i].SessionId, &token)) {
            continue;
        }
        if (!has_user(token, sid)) {
            (void)CloseHandle(token); /* It was only for the check. */
            continue;
        }
        if (found != NULL) {
            (void)CloseHandle(found); /* The active session replaces it. */
        }
        found = token;
    }
    WTSFreeMemory(sessions);
    return found;
}

static UNICODE_STRING text_at(wchar_t *text)
{
    const USHORT size = (USHORT)(wcslen(text) * sizeof *text);
    return (UNICODE_STRING){.Length = size, .MaximumLength = size, .Buffer = text};
}

/* Fills the message. Returns the name of the Windows part that does the logon. */
static const char *prepare(struct logon_request *request)
{
    wchar_t computer[NAME_CHARS];
    DWORD count = NAME_CHARS;
    const bool local = GetComputerNameW(computer, &count) != 0 && _wcsicmp(computer, request->domain) == 0;
    if (local) {
        request->message.local = (MSV1_0_S4U_LOGON){.MessageType = MsV1_0S4ULogon,
                                                    .UserPrincipalName = text_at(request->name),
                                                    .DomainName = text_at(request->domain)};
        return MSV1_0_PACKAGE_NAME;
    }
    request->message.domain = (KERB_S4U_LOGON){.MessageType = KerbS4ULogon,
                                               .ClientUpn = text_at(request->name),
                                               .ClientRealm = text_at(request->domain)};
    return MICROSOFT_KERBEROS_NAME_A;
}

static LSA_STRING short_text(char *text)
{
    const USHORT size = (USHORT)strlen(text);
    return (LSA_STRING){.Length = size, .MaximumLength = size, .Buffer = text};
}

/* A logon with no password. Only the system can do it. Windows gives no access to network drives and to
 * some saved passwords in it. */
static HANDLE log_on(struct logon_request *request)
{
    char caller[] = "alr";
    char part[NAME_CHARS];
    HANDLE authority = NULL;
    LSA_OPERATIONAL_MODE mode = 0;
    ULONG package = 0;
    TOKEN_SOURCE source = {.SourceName = "alr"};
    void *profile = NULL;
    ULONG profile_size = 0;
    LUID id = {0};
    QUOTA_LIMITS quotas;
    HANDLE token = NULL;
    NTSTATUS detail = 0;
    (void)snprintf(part, sizeof part, "%s", prepare(request)); /* It always fits. */
    LSA_STRING name = short_text(caller);
    LSA_STRING package_name = short_text(part);
    NTSTATUS status = LsaRegisterLogonProcess(&name, &authority, &mode);
    if (status != 0) {
        SetLastError(LsaNtStatusToWinError(status));
        return NULL;
    }
    status = LsaLookupAuthenticationPackage(authority, &package_name, &package);
    if (status == 0 && !AllocateLocallyUniqueId(&source.SourceIdentifier)) {
        source.SourceIdentifier = (LUID){0}; /* It is only for the log of Windows. */
    }
    if (status == 0) {
        status = LsaLogonUser(authority, &name, Network, package, request, sizeof *request, NULL, &source, &profile,
                              &profile_size, &id, &token, &quotas, &detail);
    }
    if (profile != NULL) {
        (void)LsaFreeReturnBuffer(profile); /* It fails only for a wrong pointer. */
    }
    (void)LsaDeregisterLogonProcess(authority); /* The token does not need it. */
    if (status != 0) {
        SetLastError(LsaNtStatusToWinError(status));
        return NULL;
    }
    return token;
}

static bool open_background(struct alr_windows_account *account, PSID sid)
{
    static struct logon_request request;
    static wchar_t no_desktop[] = L""; /* Windows makes one that nobody sees. */
    DWORD name_count = NAME_CHARS;
    DWORD domain_count = NAME_CHARS;
    SID_NAME_USE use = SidTypeUnknown;
    if (!LookupAccountSidW(NULL, sid, request.name, &name_count, request.domain, &domain_count, &use)) {
        return false;
    }
    HANDLE token = log_on(&request);
    account->token = token == NULL ? NULL : full_rights(token);
    if (account->token == NULL) {
        return false;
    }
    account->desktop = no_desktop;
    /* Without it, the settings of the person in the registry are missing. */
    PROFILEINFOW info = {.dwSize = sizeof info, .dwFlags = PI_NOUI, .lpUserName = request.name};
    if (!LoadUserProfileW(account->token, &info)) {
        return false;
    }
    account->profile = info.hProfile;
    return true;
}

static bool open_account(struct alr_windows_account *account, PSID sid)
{
    static wchar_t screen[] = L"winsta0\\default";
    HANDLE own = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own)) {
        return false;
    }
    const bool same = has_user(own, sid);
    (void)CloseHandle(own); /* It was only for the check. */
    if (same) {
        return true;
    }
    HANDLE token = session_token(sid);
    if (token == NULL) {
        return open_background(account, sid);
    }
    account->token = full_rights(token);
    account->desktop = screen;
    return account->token != NULL;
}

bool alr_windows_account_open(struct alr_windows_account *account, char *problem, size_t size)
{
    wchar_t text[SID_CHARS];
    PSID sid = NULL;
    *account = (struct alr_windows_account){.token = NULL};
    const DWORD length = GetEnvironmentVariableW(ACCOUNT_VARIABLE, text, SID_CHARS);
    if (length == 0) {
        return true;
    }
    if (length >= SID_CHARS || !ConvertStringSidToSidW(text, &sid)) {
        /* A text that is too long is cut. */
        (void)snprintf(problem, size, "The account for commands is not correct. Run the setup again.");
        return false;
    }
    const bool good = open_account(account, sid);
    const DWORD error = GetLastError();
    (void)LocalFree(sid); /* It fails only for a wrong pointer. */
    if (!good) {
        /* A text that is too long is cut. */
        (void)snprintf(problem, size,
                       "Windows cannot start a command in the account of the person who did the setup (error %lu). "
                       "If that person is not logged in on the Target, log in there and try again.",
                       error);
    }
    return good;
}

wchar_t *alr_windows_account_environment(const struct alr_windows_account *account)
{
    void *block = NULL;
    if (account->token == NULL) {
        return GetEnvironmentStringsW();
    }
    return CreateEnvironmentBlock(&block, account->token, FALSE) ? block : NULL;
}

void alr_windows_account_environment_free(const struct alr_windows_account *account, wchar_t *block)
{
    /* Both fail only for a wrong pointer. */
    (void)(account->token == NULL ? FreeEnvironmentStringsW(block) : DestroyEnvironmentBlock(block));
}

bool alr_windows_account_home(const struct alr_windows_account *account, char *home, size_t size)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    DWORD count = ALR_MAX_PATH_BYTES;
    if (account->token == NULL) {
        return alr_platform_environment("USERPROFILE", home, size);
    }
    return GetUserProfileDirectoryW(account->token, wide, &count) != 0 &&
           WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, home, (int)size, NULL, NULL) > 0;
}

/* A logon in the background has all its privileges turned on. Some of them, for example the one for backups, open each
 * file. Only the one that each user has stays: it permits a path through a folder that the user cannot list. */
static bool remove_privileges(HANDLE token)
{
    static union {
        TOKEN_PRIVILEGES list;
        BYTE bytes[PRIVILEGES_BYTES];
    } own;
    LUID kept;
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenPrivileges, &own, sizeof own, &size) ||
        !LookupPrivilegeValueW(NULL, L"SeChangeNotifyPrivilege", &kept)) {
        return false;
    }
    for (DWORD i = 0; i < own.list.PrivilegeCount; i++) {
        LUID_AND_ATTRIBUTES *one = (LUID_AND_ATTRIBUTES *)own.list.Privileges + i;
        if (one->Luid.LowPart != kept.LowPart || one->Luid.HighPart != kept.HighPart) {
            one->Attributes = SE_PRIVILEGE_REMOVED;
        }
    }
    /* It also succeeds if it changed only a part of the list. */
    return AdjustTokenPrivileges(token, FALSE, &own.list, 0, NULL, NULL) != 0 && GetLastError() == ERROR_SUCCESS;
}

/* True: the process has administrator rights. */
static bool is_elevated(HANDLE token, bool *elevated)
{
    TOKEN_ELEVATION elevation = {0};
    DWORD size = 0;
    const bool good = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) != 0;
    *elevated = elevation.TokenIsElevated != 0;
    return good;
}

/* The owner of a file can always change its access list. So a file of an administrator keeps the normal owner, the group
 * of the administrators. With the person as owner, each program of the person could change it without these rights. */
static bool set_owner(HANDLE token)
{
    union alr_token_user user;
    DWORD size = 0;
    bool elevated = false;
    if (!is_elevated(token, &elevated) || !GetTokenInformation(token, TokenUser, &user, sizeof user, &size)) {
        return false;
    }
    TOKEN_OWNER owner = {.Owner = user.user.User.Sid};
    return elevated || SetTokenInformation(token, TokenOwner, &owner, sizeof owner) != 0;
}

bool alr_account_refuse_links(void)
{
    HANDLE token = NULL;
    bool elevated = false;
    PROCESS_MITIGATION_REDIRECTION_TRUST_POLICY policy = {.EnforceRedirectionTrust = 1};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    const bool known = is_elevated(token, &elevated);
    (void)CloseHandle(token); /* The process keeps its token. */
    return known &&
           (!elevated || SetProcessMitigationPolicy(ProcessRedirectionTrustPolicy, &policy, sizeof policy) != 0);
}

bool alr_account_limit(void)
{
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES | TOKEN_ADJUST_DEFAULT, &token)) {
        return false;
    }
    const bool good = set_owner(token) && remove_privileges(token);
    (void)CloseHandle(token); /* The process keeps its token. */
    return good;
}

void alr_windows_account_close(struct alr_windows_account *account)
{
    if (account->profile != NULL) {
        (void)UnloadUserProfile(account->token, account->profile); /* Windows does it later if it is in use. */
    }
    if (account->token != NULL) {
        (void)CloseHandle(account->token); /* The process has its own reference. */
    }
    *account = (struct alr_windows_account){.token = NULL};
}
