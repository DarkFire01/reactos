/*
 * PROJECT:     ReactOS Local Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RPC interfaces of the Local Session Manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsm.h"

#define NDEBUG
#include <debug.h>

#define LSM_RPC_MAX_CALLS           1234

#define LSM_SESSION_CONTEXT_TAG     'sMSL'
#define LSM_ENUM_CONTEXT_TAG        'eMSL'

/* What a SESSION_HANDLE stands for */
typedef struct _LSM_SESSION_CONTEXT
{
    ULONG Tag;
    ULONG SessionId;
} LSM_SESSION_CONTEXT, *PLSM_SESSION_CONTEXT;

/* What an ENUM_HANDLE stands for */
typedef struct _LSM_ENUM_CONTEXT
{
    ULONG Tag;
    BOOL FilterByState;
    LONG State;
    BOOL Invert;
} LSM_ENUM_CONTEXT, *PLSM_ENUM_CONTEXT;

/* Local callers of every app container may use the public interfaces, as on Windows */
static const WCHAR LsmEndpointSddl[] =
    L"D:(A;;GRGWGX;;;WD)(A;;GRGWGX;;;RC)(A;;GA;;;BA)(A;;GA;;;OW)(A;;GRGWGX;;;AC)"
    L"(A;;GRGWGX;;;S-1-15-3-1024-1864111754-776273317-3666925027-2523908081-3792458206-3582472437-4114419977-1582884857)";

/* The same without the app container entries, for an advapi32 that does not know them */
static const WCHAR LsmEndpointSddlBasic[] =
    L"D:(A;;GRGWGX;;;WD)(A;;GRGWGX;;;RC)(A;;GA;;;BA)(A;;GA;;;OW)";

/* FUNCTIONS ****************************************************************/

void __RPC_FAR * __RPC_USER
MIDL_user_allocate(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

void __RPC_USER
MIDL_user_free(
    _In_opt_ void __RPC_FAR *Pointer)
{
    if (Pointer)
        HeapFree(GetProcessHeap(), 0, Pointer);
}

static
PWSTR
LsmRpcString(
    _In_ PCWSTR Source)
{
    SIZE_T Size = (wcslen(Source) + 1) * sizeof(WCHAR);
    PWSTR Copy;

    Copy = MIDL_user_allocate(Size);
    if (Copy)
        RtlCopyMemory(Copy, Source, Size);
    return Copy;
}

/**
 * @brief
 * Looks at the token of the caller of the current call. Checks the account
 * it runs as and, when asked to, whether it is in the Administrators group.
 */
static
BOOLEAN
LsmCallerIs(
    _In_ BOOLEAN AllowAdministrators,
    _Out_opt_ PULONG CallerSession)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    PSID Administrators = NULL;
    BOOL Member = FALSE;
    BOOLEAN Allowed = FALSE;
    HANDLE Token;
    DWORD Length;

    if (CallerSession)
        *CallerSession = (ULONG)-1;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return FALSE;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
    {
        RpcRevertToSelf();
        return FALSE;
    }

    if (CallerSession)
        GetTokenInformation(Token, TokenSessionId, CallerSession, sizeof(*CallerSession), &Length);

    if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length) &&
        IsWellKnownSid(User->User.Sid, WinLocalSystemSid))
    {
        Allowed = TRUE;
    }
    else if (AllowAdministrators &&
             AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                      0, 0, 0, 0, 0, 0, &Administrators))
    {
        Allowed = CheckTokenMembership(Token, Administrators, &Member) && Member;
        FreeSid(Administrators);
    }

    CloseHandle(Token);
    RpcRevertToSelf();
    return Allowed;
}

/* A session may be logged off or disconnected by itself or by an administrator */
static
BOOLEAN
LsmCallerMayControl(
    _In_ ULONG SessionId)
{
    ULONG CallerSession;

    if (LsmCallerIs(TRUE, &CallerSession))
        return TRUE;

    return CallerSession == SessionId;
}

static
BOOLEAN
LsmCallIsPrivate(
    _In_ PVOID Context)
{
    ULONG AuthnLevel = 0, AuthnSvc = 0;

    if (RpcBindingInqAuthClientW(Context, NULL, NULL, &AuthnLevel, &AuthnSvc, NULL) != RPC_S_OK)
        return FALSE;

    return AuthnLevel >= RPC_C_AUTHN_LEVEL_PKT_PRIVACY;
}

static
RPC_STATUS
CALLBACK
LsmPublicSecurityCallback(
    _In_ RPC_IF_HANDLE Interface,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Interface);

    return LsmCallIsPrivate(Context) ? RPC_S_OK : RPC_S_ACCESS_DENIED;
}

static
RPC_STATUS
CALLBACK
LsmAdminSecurityCallback(
    _In_ RPC_IF_HANDLE Interface,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Interface);

    if (!LsmCallIsPrivate(Context))
        return RPC_S_ACCESS_DENIED;

    return LsmCallerIs(TRUE, NULL) ? RPC_S_OK : RPC_S_ACCESS_DENIED;
}

static
RPC_STATUS
CALLBACK
LsmPrivateSecurityCallback(
    _In_ RPC_IF_HANDLE Interface,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Interface);

    if (!LsmCallIsPrivate(Context))
        return RPC_S_ACCESS_DENIED;

    return LsmCallerIs(FALSE, NULL) ? RPC_S_OK : RPC_S_ACCESS_DENIED;
}

static
PLSM_SESSION
LsmSessionFromHandle(
    _In_ SESSION_HANDLE Handle)
{
    PLSM_SESSION_CONTEXT Context = Handle;

    if (!Context || Context->Tag != LSM_SESSION_CONTEXT_TAG)
        return NULL;

    return LsmFindSession(Context->SessionId);
}

static
PLSM_ENUM_CONTEXT
LsmEnumFromHandle(
    _In_ ENUM_HANDLE Handle)
{
    PLSM_ENUM_CONTEXT Context = Handle;

    if (!Context || Context->Tag != LSM_ENUM_CONTEXT_TAG)
        return NULL;

    return Context;
}

/* TermSrvSession ***********************************************************/

HRESULT
RpcOpenSession(
    _In_ handle_t hBinding,
    _In_ LONG SessionId,
    _Out_ SESSION_HANDLE *phSession)
{
    PLSM_SESSION_CONTEXT Context;
    PLSM_SESSION Session;

    UNREFERENCED_PARAMETER(hBinding);

    if (!phSession)
        return E_INVALIDARG;
    *phSession = NULL;

    Session = LsmFindSession((ULONG)SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    LsmDereferenceSession(Session);

    Context = MIDL_user_allocate(sizeof(*Context));
    if (!Context)
        return E_OUTOFMEMORY;

    Context->Tag = LSM_SESSION_CONTEXT_TAG;
    Context->SessionId = (ULONG)SessionId;
    *phSession = Context;
    return S_OK;
}

HRESULT
RpcCloseSession(
    _Inout_ SESSION_HANDLE *phSession)
{
    PLSM_SESSION_CONTEXT Context;

    if (!phSession || !*phSession)
        return E_HANDLE;

    Context = *phSession;
    if (Context->Tag != LSM_SESSION_CONTEXT_TAG)
        return E_HANDLE;

    Context->Tag = 0;
    MIDL_user_free(Context);
    *phSession = NULL;
    return S_OK;
}

HRESULT
RpcConnect(
    _In_ SESSION_HANDLE hSession,
    _In_ LONG TargetSessionId,
    _In_ WCHAR *szPassword)
{
    UNREFERENCED_PARAMETER(hSession);
    UNREFERENCED_PARAMETER(TargetSessionId);
    UNREFERENCED_PARAMETER(szPassword);

    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcDisconnect(
    _In_ SESSION_HANDLE hSession)
{
    PLSM_SESSION Session;
    ULONG SessionId;

    ULONG CallerSession;
    BOOLEAN Privileged;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    SessionId = Session->SessionId;
    LsmDereferenceSession(Session);

    Privileged = LsmCallerIs(TRUE, &CallerSession);
    if (!Privileged && CallerSession != SessionId)
        return E_ACCESSDENIED;

    /* The client is told whether its own user or somebody else let it go */
    return LsmDisconnectSession(SessionId,
                                (CallerSession == SessionId) ? LSM_DISCONNECT_BY_USER : LSM_DISCONNECT_BY_RPC);
}

HRESULT
RpcLogoff(
    _In_ SESSION_HANDLE hSession)
{
    PLSM_SESSION Session;
    ULONG SessionId;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    SessionId = Session->SessionId;
    LsmDereferenceSession(Session);

    if (!LsmCallerMayControl(SessionId))
        return E_ACCESSDENIED;

    /* No user logs on to a created session yet, so logging it off ends it */
    DPRINT1("LSM: logoff of session %lu requested\n", SessionId);
    return LsmTerminateSession(SessionId);
}

HRESULT
RpcGetUserName(
    _In_ SESSION_HANDLE hSession,
    _Out_ WCHAR **pszUserName,
    _Out_ WCHAR **pszDomain)
{
    PLSM_SESSION Session;
    HRESULT Result = S_OK;

    *pszUserName = NULL;
    *pszDomain = NULL;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    LsmRefreshSession(Session);
    *pszUserName = LsmRpcString(Session->UserName);
    *pszDomain = LsmRpcString(Session->Domain);
    if (!*pszUserName || !*pszDomain)
        Result = E_OUTOFMEMORY;

    LsmDereferenceSession(Session);
    return Result;
}

HRESULT
RpcGetTerminalName(
    _In_ SESSION_HANDLE hSession,
    _Out_ WCHAR **pszTerminalName)
{
    PLSM_SESSION Session;

    *pszTerminalName = NULL;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    *pszTerminalName = LsmRpcString(Session->Name);
    LsmDereferenceSession(Session);

    return *pszTerminalName ? S_OK : E_OUTOFMEMORY;
}

HRESULT
RpcGetState(
    _In_ SESSION_HANDLE hSession,
    _Out_ LONG *plState)
{
    PLSM_SESSION Session;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    LsmRefreshSession(Session);
    *plState = LsmPublicState(Session->State);
    LsmDereferenceSession(Session);
    return S_OK;
}

HRESULT
RpcIsSessionDesktopLocked(
    _In_ SESSION_HANDLE hSession)
{
    PLSM_SESSION Session;
    HRESULT Result;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    Result = (Session->State == LsmStateLocked || Session->State == LsmStateDisconnectedLocked) ? S_OK : S_FALSE;
    LsmDereferenceSession(Session);
    return Result;
}

HRESULT
RpcShowMessageBox(
    _In_ SESSION_HANDLE hSession,
    _In_ WCHAR *szTitle,
    _In_ WCHAR *szMessage,
    _In_ ULONG ulStyle,
    _In_ ULONG ulTimeout,
    _Out_ ULONG *pulResponse,
    _In_ BOOL bDoNotWait)
{
    UNREFERENCED_PARAMETER(hSession);
    UNREFERENCED_PARAMETER(szTitle);
    UNREFERENCED_PARAMETER(szMessage);
    UNREFERENCED_PARAMETER(ulStyle);
    UNREFERENCED_PARAMETER(ulTimeout);
    UNREFERENCED_PARAMETER(bDoNotWait);

    *pulResponse = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetTimes(
    _In_ SESSION_HANDLE hSession,
    _Out_ hyper *pConnectTime,
    _Out_ hyper *pDisconnectTime,
    _Out_ hyper *pLogonTime)
{
    PLSM_SESSION Session;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    LsmRefreshSession(Session);
    *pConnectTime = Session->ConnectTime.QuadPart;
    *pDisconnectTime = Session->DisconnectTime.QuadPart;
    *pLogonTime = Session->LogonTime.QuadPart;
    LsmDereferenceSession(Session);
    return S_OK;
}

HRESULT
RpcGetSessionCounters(
    _In_ handle_t hBinding,
    _Inout_ PTS_COUNTER pCounter,
    _In_ ULONG uEntries)
{
    UNREFERENCED_PARAMETER(hBinding);
    UNREFERENCED_PARAMETER(pCounter);
    UNREFERENCED_PARAMETER(uEntries);

    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetSessionInformation(
    _In_ handle_t hBinding,
    _In_ LONG SessionId,
    _Out_ PLSMSESSIONINFORMATION pSessionInfo)
{
    PLSM_SESSION Session;

    UNREFERENCED_PARAMETER(hBinding);

    RtlZeroMemory(pSessionInfo, sizeof(*pSessionInfo));

    Session = LsmFindSession((ULONG)SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    LsmRefreshSession(Session);
    pSessionInfo->pszUserName = LsmRpcString(Session->UserName);
    pSessionInfo->pszDomain = LsmRpcString(Session->Domain);
    pSessionInfo->pszTerminalName = LsmRpcString(Session->Name);
    pSessionInfo->SessionState = LsmPublicState(Session->State);
    pSessionInfo->DesktopLocked = (Session->State == LsmStateLocked || Session->State == LsmStateDisconnectedLocked);
    pSessionInfo->ConnectTime = Session->ConnectTime.QuadPart;
    pSessionInfo->DisconnectTime = Session->DisconnectTime.QuadPart;
    pSessionInfo->LogonTime = Session->LogonTime.QuadPart;
    LsmDereferenceSession(Session);

    if (!pSessionInfo->pszUserName || !pSessionInfo->pszDomain || !pSessionInfo->pszTerminalName)
        return E_OUTOFMEMORY;

    return S_OK;
}

HRESULT
RpcSwitchToServicesSession(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcRevertFromServicesSession(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetLoggedOnCount(
    _In_ handle_t hBinding,
    _Out_ ULONG *pUserSessions,
    _Out_ ULONG *pDeviceSessions)
{
    PLSM_SESSION *Sessions;
    ULONG Count, Index, Users = 0;

    UNREFERENCED_PARAMETER(hBinding);

    Count = LsmSnapshotSessions(&Sessions);
    for (Index = 0; Index < Count; Index++)
    {
        LsmRefreshSession(Sessions[Index]);
        if (Sessions[Index]->UserName[0])
            Users++;
    }
    LsmFreeSnapshot(Sessions, Count);

    *pUserSessions = Users;
    *pDeviceSessions = 0;
    return S_OK;
}

HRESULT
RpcGetSessionType(
    _In_ handle_t hBinding,
    _In_ LONG *SessionId,
    _Out_ ULONG *pSessionType)
{
    UNREFERENCED_PARAMETER(hBinding);
    UNREFERENCED_PARAMETER(SessionId);

    *pSessionType = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetSessionInformationEx(
    _In_ handle_t hBinding,
    _In_ LONG SessionId,
    _In_ DWORD Level,
    _Out_ PLSMSESSIONINFORMATION_EX LSMSessionInfoExPtr)
{
    PLSM_SESSIONINFO_EX_LEVEL1 Info = &LSMSessionInfoExPtr->Data.LSM_SessionInfo_Level1;
    PLSM_SESSION Session;

    UNREFERENCED_PARAMETER(hBinding);

    RtlZeroMemory(LSMSessionInfoExPtr, sizeof(*LSMSessionInfoExPtr));
    LSMSessionInfoExPtr->Level = 1;

    if (Level != 1)
        return E_INVALIDARG;

    Session = LsmFindSession((ULONG)SessionId);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    LsmRefreshSession(Session);
    Info->SessionState = LsmPublicState(Session->State);
    wcscpy(Info->SessionName, Session->Name);
    wcscpy(Info->DomainName, Session->Domain);
    wcscpy(Info->UserName, Session->UserName);
    Info->ConnectTime = Session->ConnectTime.QuadPart;
    Info->DisconnectTime = Session->DisconnectTime.QuadPart;
    Info->LogonTime = Session->LogonTime.QuadPart;
    LsmDereferenceSession(Session);
    return S_OK;
}

HRESULT
RpcIsTerminalRemote(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcIsBoundToCacheTerminal(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcConnectAndLockTargetDesktop(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetActivityId(
    _In_ SESSION_HANDLE hSession,
    _Out_ GUID *pActivityId)
{
    PLSM_SESSION Session;

    Session = LsmSessionFromHandle(hSession);
    if (!Session)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    *pActivityId = Session->ActivityId;
    LsmDereferenceSession(Session);
    return S_OK;
}

void __RPC_USER
SESSION_HANDLE_rundown(
    _In_ SESSION_HANDLE hSession)
{
    PLSM_SESSION_CONTEXT Context = hSession;

    if (Context && Context->Tag == LSM_SESSION_CONTEXT_TAG)
    {
        Context->Tag = 0;
        MIDL_user_free(Context);
    }
}

/* TermSrvNotification ******************************************************/

HRESULT
RpcWaitForSessionState(
    _In_ handle_t hBinding,
    _In_ LONG SessionId,
    _In_ LONG State,
    _In_ ULONG Timeout)
{
    UNREFERENCED_PARAMETER(hBinding);

    return LsmWaitForPublicState((ULONG)SessionId, State, Timeout);
}

HRESULT
RpcRegisterAsyncNotification(
    _In_ handle_t hBinding,
    _In_ LONG SessionId,
    _In_ TNotificationId Mask,
    _Out_ NOTIFY_HANDLE *phNotify)
{
    UNREFERENCED_PARAMETER(hBinding);
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(Mask);

    *phNotify = NULL;
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcWaitAsyncNotification(
    _In_ NOTIFY_HANDLE hNotify,
    _Out_ PSESSION_CHANGE *SessionChange,
    _Out_ ULONG *pEntries)
{
    UNREFERENCED_PARAMETER(hNotify);

    *SessionChange = NULL;
    *pEntries = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcUnRegisterAsyncNotification(
    _Inout_ NOTIFY_HANDLE *phNotify)
{
    if (phNotify)
        *phNotify = NULL;
    return S_OK;
}

void __RPC_USER
NOTIFY_HANDLE_rundown(
    _In_ NOTIFY_HANDLE hNotify)
{
    UNREFERENCED_PARAMETER(hNotify);
}

/* TermSrvEnumeration *******************************************************/

HRESULT
RpcOpenEnum(
    _In_ handle_t hBinding,
    _Out_ ENUM_HANDLE *phEnum)
{
    PLSM_ENUM_CONTEXT Context;

    UNREFERENCED_PARAMETER(hBinding);

    *phEnum = NULL;

    Context = MIDL_user_allocate(sizeof(*Context));
    if (!Context)
        return E_OUTOFMEMORY;

    Context->Tag = LSM_ENUM_CONTEXT_TAG;
    *phEnum = Context;
    return S_OK;
}

HRESULT
RpcCloseEnum(
    _Inout_ ENUM_HANDLE *phEnum)
{
    PLSM_ENUM_CONTEXT Context;

    if (!phEnum)
        return E_HANDLE;

    Context = LsmEnumFromHandle(*phEnum);
    if (!Context)
        return E_HANDLE;

    Context->Tag = 0;
    MIDL_user_free(Context);
    *phEnum = NULL;
    return S_OK;
}

HRESULT
RpcFilterByState(
    _In_ ENUM_HANDLE hEnum,
    _In_ LONG State,
    _In_ BOOL bInvert)
{
    PLSM_ENUM_CONTEXT Context = LsmEnumFromHandle(hEnum);

    if (!Context)
        return E_HANDLE;

    Context->FilterByState = TRUE;
    Context->State = State;
    Context->Invert = bInvert;
    return S_OK;
}

HRESULT
RpcFilterByCallersName(
    _In_ ENUM_HANDLE hEnum)
{
    UNREFERENCED_PARAMETER(hEnum);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcEnumAddFilter(
    _In_ ENUM_HANDLE hEnum,
    _In_ ENUM_HANDLE hSubEnum)
{
    UNREFERENCED_PARAMETER(hEnum);
    UNREFERENCED_PARAMETER(hSubEnum);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetEnumResult(
    _In_ ENUM_HANDLE hEnum,
    _Out_ PSESSIONENUM *ppSessionEnumResult,
    _In_ DWORD Level,
    _Out_ ULONG *pEntries)
{
    PLSM_ENUM_CONTEXT Context = LsmEnumFromHandle(hEnum);
    PSESSIONENUM_LEVEL2 Entry;
    PLSM_SESSION *Sessions;
    PSESSIONENUM Result;
    ULONG Count, Index, Used = 0;
    LONG State;
    BOOL Match;

    *ppSessionEnumResult = NULL;
    *pEntries = 0;

    if (!Context)
        return E_HANDLE;

    /* Newer levels than this server knows get the newest it has */
    if (Level == 0)
        return E_INVALIDARG;
    if (Level > 2)
        Level = 2;

    Count = LsmSnapshotSessions(&Sessions);
    if (!Count)
    {
        LsmFreeSnapshot(Sessions, Count);
        return S_OK;
    }

    Result = MIDL_user_allocate(Count * sizeof(*Result));
    if (!Result)
    {
        LsmFreeSnapshot(Sessions, Count);
        return E_OUTOFMEMORY;
    }

    for (Index = 0; Index < Count; Index++)
    {
        LsmRefreshSession(Sessions[Index]);
        State = LsmPublicState(Sessions[Index]->State);

        if (Context->FilterByState)
        {
            Match = (State == Context->State);
            if (Context->Invert ? Match : !Match)
                continue;
        }

        /* Level 2 starts with the fields of level 1 */
        Result[Used].Level = Level;
        Entry = &Result[Used].Data.SessionEnum_Level2;
        Entry->SessionId = (LONG)Sessions[Index]->SessionId;
        Entry->State = State;
        wcscpy(Entry->Name, Sessions[Index]->Name);
        if (Level == 2)
            Entry->bFullDesktop = TRUE;
        Used++;
    }

    LsmFreeSnapshot(Sessions, Count);

    *ppSessionEnumResult = Result;
    *pEntries = Used;
    return S_OK;
}

HRESULT
RpcFilterBySessionType(
    _In_ ENUM_HANDLE hEnum,
    _In_ GUID *pSessionType)
{
    UNREFERENCED_PARAMETER(hEnum);
    UNREFERENCED_PARAMETER(pSessionType);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcFilterByLicenseType(
    _In_ ENUM_HANDLE hEnum,
    _In_ GUID *pLicenseType)
{
    UNREFERENCED_PARAMETER(hEnum);
    UNREFERENCED_PARAMETER(pLicenseType);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcGetSessionIds(
    _In_ handle_t hBinding,
    _In_ SESSION_FILTER Filter,
    _In_ ULONG MaxEntries,
    _Out_ LONG **pSessionIds,
    _Out_ ULONG *pcSessionIds)
{
    PLSM_SESSION *Sessions;
    ULONG Count, Index, Used;
    LONG *Ids;

    UNREFERENCED_PARAMETER(hBinding);

    *pSessionIds = NULL;
    *pcSessionIds = 0;

    if (Filter != SF_SERVICES_SESSION_POPUP || !MaxEntries)
        return E_INVALIDARG;

    Count = LsmSnapshotSessions(&Sessions);
    Used = min(Count, MaxEntries);

    Ids = MIDL_user_allocate(max(Used, 1) * sizeof(*Ids));
    if (!Ids)
    {
        LsmFreeSnapshot(Sessions, Count);
        return E_OUTOFMEMORY;
    }

    for (Index = 0; Index < Used; Index++)
        Ids[Index] = (LONG)Sessions[Index]->SessionId;

    LsmFreeSnapshot(Sessions, Count);

    *pSessionIds = Ids;
    *pcSessionIds = Used;
    return (Count > MaxEntries) ? HRESULT_FROM_WIN32(ERROR_MORE_DATA) : S_OK;
}

void __RPC_USER
ENUM_HANDLE_rundown(
    _In_ ENUM_HANDLE hEnum)
{
    PLSM_ENUM_CONTEXT Context = LsmEnumFromHandle(hEnum);

    if (Context)
    {
        Context->Tag = 0;
        MIDL_user_free(Context);
    }
}

/* LsmSessionAdmin **********************************************************/

HRESULT
RpcBroadcastSystemMessage(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcSendWindowMessage(
    _In_ handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

HRESULT
RpcCreateSession(
    _In_ handle_t hBinding,
    _In_ PLSM_CREATE_SESSION_INFO Info,
    _In_ LSM_CREATE_WAIT_STATE WaitState,
    _In_ ULONG Timeout,
    _In_ LONG ReconnectTargetId,
    _Out_ LONG *SessionId,
    _Out_ GUID *ActivityId)
{
    WCHAR Command[128];
    PCWSTR InitialCommand = NULL;
    ULONG NewId = (ULONG)-1;
    SIZE_T Length;
    HRESULT Result;

    UNREFERENCED_PARAMETER(hBinding);

    *SessionId = -1;
    RtlZeroMemory(ActivityId, sizeof(*ActivityId));

    /* The interface security callback is not run by every rpcrt4, so check here too */
    if (!LsmCallerIs(TRUE, NULL))
    {
        DPRINT1("LSM: session creation refused, the caller is not an administrator\n");
        return E_ACCESSDENIED;
    }

    if (!Info || WaitState > LsmCreateWaitLoggedOn)
        return E_INVALIDARG;

    if (Info->InitialCommand && Info->InitialCommandLength)
    {
        Length = Info->InitialCommandLength / sizeof(WCHAR);
        if (Length >= ARRAYSIZE(Command))
            return E_INVALIDARG;

        RtlCopyMemory(Command, Info->InitialCommand, Length * sizeof(WCHAR));
        Command[Length] = UNICODE_NULL;
        InitialCommand = Command;
    }

    if (ReconnectTargetId != -1)
        DPRINT1("LSM: reconnect target %ld ignored, there are no terminals yet\n", ReconnectTargetId);

    DPRINT1("LSM: RpcCreateSession wait %d timeout %lu\n", WaitState, Timeout);

    Result = LsmCreateSession(InitialCommand, WaitState, Timeout, &NewId, ActivityId);
    if (SUCCEEDED(Result))
        *SessionId = (LONG)NewId;
    else
        DPRINT1("LSM: RpcCreateSession failed, 0x%08lx\n", Result);

    return Result;
}

HRESULT
RpcTerminateSession(
    _In_ handle_t hBinding,
    _In_ LONG SessionId)
{
    UNREFERENCED_PARAMETER(hBinding);

    if (!LsmCallerIs(TRUE, NULL))
    {
        DPRINT1("LSM: termination of session %ld refused, the caller is not an administrator\n", SessionId);
        return E_ACCESSDENIED;
    }

    DPRINT1("LSM: RpcTerminateSession(%ld)\n", SessionId);
    return LsmTerminateSession((ULONG)SessionId);
}

/* LsmSessionPrivate ********************************************************/

HRESULT
RpcGetUserToken(
    _In_ handle_t hBinding,
    _In_ LONG SessionId,
    _Out_ ULONGLONG *Token)
{
    HANDLE UserToken = NULL, Caller, Remote = NULL;
    ULONG CallerId = 0;
    HRESULT Result;

    *Token = 0;

    if (!LsmCallerIs(FALSE, NULL))
        return E_ACCESSDENIED;

    if (I_RpcBindingInqLocalClientPID(hBinding, &CallerId) != RPC_S_OK)
        return E_ACCESSDENIED;

    Result = LsmGetSessionUserToken((ULONG)SessionId, &UserToken);
    if (FAILED(Result))
        return Result;

    Caller = OpenProcess(PROCESS_DUP_HANDLE, FALSE, CallerId);
    if (!Caller)
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(UserToken);
        return Result;
    }

    /* The token goes into the caller, which closes it */
    if (DuplicateHandle(GetCurrentProcess(), UserToken, Caller, &Remote, 0, FALSE, DUPLICATE_SAME_ACCESS))
        *Token = (ULONGLONG)(ULONG_PTR)Remote;
    else
        Result = HRESULT_FROM_WIN32(GetLastError());

    CloseHandle(Caller);
    CloseHandle(UserToken);
    return Result;
}

/**
 * @brief
 * winlogon reports the end of a logon, like RpcLoggedOnCompleted of 26100.
 * The session is the one of the calling process.
 */
HRESULT
RpcLoggedOnCompleted(
    _In_ handle_t hBinding)
{
    ULONG CallerId = 0, SessionId = 0;

    if (!LsmCallerIs(FALSE, NULL))
        return E_ACCESSDENIED;

    if (I_RpcBindingInqLocalClientPID(hBinding, &CallerId) != RPC_S_OK)
        return E_ACCESSDENIED;

    if (!ProcessIdToSessionId(CallerId, &SessionId))
        return HRESULT_FROM_WIN32(GetLastError());

    return LsmLoggedOnCompleted(SessionId);
}

/* Registration *************************************************************/

typedef struct _LSM_INTERFACE
{
    RPC_IF_HANDLE *Spec;
    RPC_IF_CALLBACK_FN *Callback;
} LSM_INTERFACE;

static const LSM_INTERFACE LsmInterfaces[] =
{
    {&TermSrvSession_v1_0_s_ifspec, LsmPublicSecurityCallback},
    {&TermSrvNotification_v1_0_s_ifspec, LsmPublicSecurityCallback},
    {&TermSrvEnumeration_v1_0_s_ifspec, LsmPublicSecurityCallback},
    {&LsmSessionAdmin_v1_0_s_ifspec, LsmAdminSecurityCallback},
    {&LsmSessionPrivate_v1_0_s_ifspec, LsmPrivateSecurityCallback},
};

DWORD
LsmRpcStart(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    RPC_STATUS Status;
    ULONG Index;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(LsmEndpointSddl, SDDL_REVISION_1, &Descriptor, NULL) &&
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(LsmEndpointSddlBasic, SDDL_REVISION_1, &Descriptor, NULL))
    {
        DPRINT1("LSM: building the endpoint security failed, %lu\n", GetLastError());
        Descriptor = NULL;
    }

    Status = RpcServerUseProtseqEpW((RPC_WSTR)LSM_RPC_PROTSEQ,
                                    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                    (RPC_WSTR)LSM_RPC_ENDPOINT,
                                    Descriptor);
    if (Descriptor)
        LocalFree(Descriptor);

    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
    {
        DPRINT1("LSM: RpcServerUseProtseqEpW failed, %lu\n", Status);
        return Status;
    }

    for (Index = 0; Index < ARRAYSIZE(LsmInterfaces); Index++)
    {
        Status = RpcServerRegisterIf3(*LsmInterfaces[Index].Spec,
                                      NULL,
                                      NULL,
                                      RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_SECURE_ONLY,
                                      LSM_RPC_MAX_CALLS,
                                      (UINT)-1,
                                      LsmInterfaces[Index].Callback,
                                      NULL);
        if (Status != RPC_S_OK)
        {
            DPRINT1("LSM: registering interface %lu failed, %lu\n", Index, Status);
            while (Index > 0)
            {
                Index -= 1;
                RpcServerUnregisterIf(*LsmInterfaces[Index].Spec, NULL, FALSE);
            }
            return Status;
        }
    }

    DPRINT1("LSM: serving ncalrpc:[%S]\n", LSM_RPC_ENDPOINT);
    return RPC_S_OK;
}

VOID
LsmRpcStop(VOID)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(LsmInterfaces); Index++)
        RpcServerUnregisterIf(*LsmInterfaces[Index].Spec, NULL, FALSE);
}
