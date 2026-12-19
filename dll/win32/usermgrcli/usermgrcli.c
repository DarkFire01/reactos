/*
 * PROJECT:     ReactOS User Manager Client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Exported User Manager client routines
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "usermgrcli.h"

/*
 * There is no User Manager service, so requests are answered in process
 * for the users this process can see. Status codes follow what the service
 * returns for the same caller.
 */

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);

    return TRUE;
}

/* Session that hosts services; there are no utility sessions here */
static
ULONG
UmpServiceSessionId(VOID)
{
    return 0;
}

static
BOOLEAN
UmpTokenIsSandboxed(
    _In_ HANDLE Token)
{
    PTOKEN_MANDATORY_LABEL Label;
    PUCHAR Count;
    BOOLEAN Sandboxed = FALSE;

    if (UmpTokenIsAppContainer(Token))
        return TRUE;

    if (FAILED(UmpQueryToken(Token, TokenIntegrityLevel, (PVOID *)&Label)))
        return FALSE;

    Count = GetSidSubAuthorityCount(Label->Label.Sid);
    if (Count && *Count &&
        *GetSidSubAuthority(Label->Label.Sid, *Count - 1) < SECURITY_MANDATORY_MEDIUM_RID)
    {
        Sandboxed = TRUE;
    }

    LocalFree(Label);
    return Sandboxed;
}

/* Resolves a user by SID in the caller session and returns its context or token */
static
HRESULT
UmpLookupUserBySid(
    _In_ PSID Sid,
    _Out_opt_ PULONG64 Context,
    _Out_opt_ PHANDLE Token)
{
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PUMP_USER User;
    HRESULT Status;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    UmpCollectUsers(&List);

    User = UmpFindUserBySid(&List, Sid, Caller.SessionId);
    if (!User)
        Status = UMP_E_NO_USER;
    else
        Status = UmpCheckCallerForUser(&Caller, User);

    if (SUCCEEDED(Status))
    {
        if (Context)
            *Context = User->Context;
        if (Token)
            Status = UmpDuplicateForCaller(&Caller, User, Token);
    }

    UmpFreeUsers(&List);
    UmpFreeCaller(&Caller);
    return Status;
}

static
HRESULT
UmpSidFromName(
    _In_ PCWSTR Name,
    _Outptr_ PSID *Sid)
{
    SID_NAME_USE Use;
    WCHAR Domain[256];
    DWORD DomainSize = ARRAYSIZE(Domain);
    DWORD SidSize = 0;
    PSID Buffer;

    *Sid = NULL;

    LookupAccountNameW(NULL, Name, NULL, &SidSize, Domain, &DomainSize, &Use);
    if (SidSize == 0)
        return UMP_E_NO_USER;

    Buffer = LocalAlloc(LMEM_FIXED, SidSize);
    if (!Buffer)
        return E_OUTOFMEMORY;

    DomainSize = ARRAYSIZE(Domain);
    if (!LookupAccountNameW(NULL, Name, Buffer, &SidSize, Domain, &DomainSize, &Use))
    {
        LocalFree(Buffer);
        return UMP_E_NO_USER;
    }

    *Sid = Buffer;
    return S_OK;
}

/**
 * @brief Returns a token of the interactive user of a session, as WTSQueryUserToken does.
 */
BOOL
WINAPI
QueryUserToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE Token)
{
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PUMP_USER User;
    DWORD Error = ERROR_SUCCESS;

    if (!Token)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    *Token = NULL;

    if (FAILED(UmpGetCaller(&Caller)))
        return FALSE;

    if (!Caller.Tcb)
    {
        UmpFreeCaller(&Caller);
        SetLastError(ERROR_PRIVILEGE_NOT_HELD);
        return FALSE;
    }

    UmpCollectUsers(&List);

    User = UmpFindUserBySession(&List, SessionId);
    if (!User)
        Error = ERROR_NO_TOKEN;
    else if (!DuplicateTokenEx(User->Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, Token))
        Error = GetLastError();

    UmpFreeUsers(&List);
    UmpFreeCaller(&Caller);

    if (Error != ERROR_SUCCESS)
    {
        *Token = NULL;
        SetLastError(Error);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Reports session 0 when it has a signed in user.
 *
 * Kept from the single session design; multi session SKUs refuse it.
 */
BOOL
WINAPI
QueryActiveSession(
    _Out_ PULONG SessionId)
{
    HANDLE Token = NULL;
    BOOL Result;

    *SessionId = (ULONG)-1;

    if (RtlIsMultiSessionSku())
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    Result = QueryUserToken(0, &Token);
    if (Result)
    {
        CloseHandle(Token);
        *SessionId = 0;
    }

    return Result;
}

BOOL
WINAPI
IsInteractiveUserSession(
    _In_ ULONG SessionId)
{
    ULONG ActiveSession = 0;

    if (RtlIsMultiSessionSku())
        return SessionId != UmpServiceSessionId();

    if (!QueryActiveSession(&ActiveSession))
        return FALSE;

    return SessionId == ActiveSession;
}

BOOL
WINAPI
RegisterUsertokenForNoWinlogon(VOID)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

HRESULT
WINAPI
UMgrpGetRegistryLocation(VOID)
{
    return E_NOTIMPL;
}

/**
 * @brief Returns the user context of a token, or of the caller when Token is NULL.
 */
HRESULT
WINAPI
UMgrQueryUserContext(
    _In_opt_ HANDLE Token,
    _Out_ PULONG64 Context)
{
    UMP_CALLER Caller;
    HRESULT Status;

    if (!Context)
        return UMP_E_NULL_REF;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    /* An app container may only ask about itself */
    if (Caller.AppContainer && Token)
    {
        Status = E_ACCESSDENIED;
    }
    else
    {
        *Context = 0;
        Status = UmpGetTokenContext(Token ? Token : Caller.Token, Context);
    }

    UmpFreeCaller(&Caller);
    return Status;
}

HRESULT
WINAPI
UMgrQueryUserContextFromSid(
    _In_ PCWSTR SidString,
    _Out_ PULONG64 Context)
{
    PSID Sid;
    HRESULT Status;

    if (!SidString || !Context)
        return UMP_E_NULL_REF;

    *Context = 0;

    if (!ConvertStringSidToSidW(SidString, &Sid))
        return E_INVALIDARG;

    Status = UmpLookupUserBySid(Sid, Context, NULL);
    LocalFree(Sid);
    return Status;
}

HRESULT
WINAPI
UMgrQueryUserContextFromName(
    _In_ PCWSTR UserName,
    _Out_ PULONG64 Context)
{
    PSID Sid;
    HRESULT Status;

    if (!UserName || !Context)
        return UMP_E_NULL_REF;

    *Context = 0;

    Status = UmpSidFromName(UserName, &Sid);
    if (FAILED(Status))
        return Status;

    Status = UmpLookupUserBySid(Sid, Context, NULL);
    LocalFree(Sid);
    return Status;
}

/**
 * @brief Returns a token for the user behind a context.
 */
HRESULT
WINAPI
UMgrQueryUserToken(
    _In_ ULONG64 Context,
    _Out_ PHANDLE Token)
{
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PUMP_USER User;
    HRESULT Status;

    if (!Token)
        return UMP_E_NULL_REF;

    if (Context == 0)
        return E_INVALIDARG;

    *Token = NULL;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    UmpCollectUsers(&List);

    User = UmpFindUserByContext(&List, Context);
    if (!User)
        Status = UMP_E_NO_USER;
    else
        Status = UmpCheckCallerForUser(&Caller, User);

    if (SUCCEEDED(Status))
        Status = UmpDuplicateForCaller(&Caller, User, Token);

    UmpFreeUsers(&List);
    UmpFreeCaller(&Caller);
    return Status;
}

HRESULT
WINAPI
UMgrQueryUserTokenFromSid(
    _In_ PCWSTR SidString,
    _Out_ PHANDLE Token)
{
    PSID Sid;
    HRESULT Status;

    if (!SidString || !Token)
        return UMP_E_NULL_REF;

    *Token = NULL;

    if (!ConvertStringSidToSidW(SidString, &Sid))
        return E_INVALIDARG;

    Status = UmpLookupUserBySid(Sid, NULL, Token);
    LocalFree(Sid);
    return Status;
}

HRESULT
WINAPI
UMgrQueryUserTokenFromName(
    _In_ PCWSTR UserName,
    _Out_ PHANDLE Token)
{
    PSID Sid;
    HRESULT Status;

    if (!UserName || !Token)
        return UMP_E_NULL_REF;

    *Token = NULL;

    Status = UmpSidFromName(UserName, &Sid);
    if (FAILED(Status))
        return Status;

    Status = UmpLookupUserBySid(Sid, NULL, Token);
    LocalFree(Sid);
    return Status;
}

/**
 * @brief Returns a token for the shell user of a session.
 */
HRESULT
WINAPI
UMgrGetSessionActiveShellUserToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE Token)
{
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PUMP_USER User;
    HRESULT Status;

    if (!Token)
        return UMP_E_NULL_REF;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (Caller.AppContainer)
    {
        UmpFreeCaller(&Caller);
        return E_ACCESSDENIED;
    }

    *Token = NULL;
    UmpCollectUsers(&List);

    User = UmpFindUserBySession(&List, SessionId);
    if (!User)
        Status = UMP_E_NO_USER;
    else
        Status = UmpCheckCallerForUser(&Caller, User);

    if (SUCCEEDED(Status))
        Status = UmpDuplicateForCaller(&Caller, User, Token);

    UmpFreeUsers(&List);
    UmpFreeCaller(&Caller);
    return Status;
}

/**
 * @brief Returns the token kept for the service session.
 *
 * Only utility sessions keep such a token and they need the service, so a
 * privileged caller gets ERROR_NO_TOKEN like on a regular install.
 */
HRESULT
WINAPI
UMgrQuerySessionUserToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE Token)
{
    UMP_CALLER Caller;
    HRESULT Status;

    if (!Token)
        return UMP_E_NULL_REF;

    *Token = NULL;

    if (SessionId != UmpServiceSessionId())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (!Caller.Tcb && !Caller.Impersonate)
        Status = UMP_E_NO_PRIVILEGE;
    else
        Status = HRESULT_FROM_WIN32(ERROR_NO_TOKEN);

    UmpFreeCaller(&Caller);
    return Status;
}

/**
 * @brief Lists the signed in users and their sessions.
 *
 * The array is freed with UMgrFreeSessionUsers.
 */
HRESULT
WINAPI
UMgrEnumerateSessionUsers(
    _Out_ PULONG Count,
    _Outptr_result_buffer_maybenull_(*Count) PUMGR_SESSION_USER *Users)
{
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PUMGR_SESSION_USER Array;
    HRESULT Status;
    ULONG Index;

    if (!Count || !Users)
        return UMP_E_NULL_REF;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    /* Only TCB callers and the service session may list users */
    if (Caller.AppContainer ||
        (!Caller.Tcb && Caller.SessionId != UmpServiceSessionId()))
    {
        UmpFreeCaller(&Caller);
        return E_ACCESSDENIED;
    }

    *Count = 0;
    *Users = NULL;

    UmpCollectUsers(&List);

    if (List.Count)
    {
        Array = LocalAlloc(LMEM_ZEROINIT, List.Count * sizeof(*Array));
        if (!Array)
        {
            Status = E_OUTOFMEMORY;
        }
        else
        {
            for (Index = 0; Index < List.Count; Index++)
            {
                Array[Index].UserContext = List.Users[Index].Context;
                Array[Index].SessionId = List.Users[Index].SessionId;
            }

            *Count = List.Count;
            *Users = Array;
        }
    }

    UmpFreeUsers(&List);
    UmpFreeCaller(&Caller);
    return Status;
}

VOID
WINAPI
UMgrFreeSessionUsers(
    _In_opt_ PUMGR_SESSION_USER Users)
{
    if (Users)
        LocalFree(Users);
}

/**
 * @brief Tells whether a token may activate objects for the user of a context.
 */
HRESULT
WINAPI
UMgrIsAllowedToActivateAsUser(
    _In_ HANDLE Token,
    _In_ ULONG64 Context,
    _Out_ PBOOLEAN Allowed)
{
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PTOKEN_USER Owner = NULL;
    PUMP_USER User;
    HRESULT Status;

    if (!Allowed)
        return UMP_E_NULL_REF;

    if (Context == 0 || !Token)
        return E_INVALIDARG;

    *Allowed = FALSE;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    UmpCollectUsers(&List);

    User = UmpFindUserByContext(&List, Context);
    if (!User)
        Status = UMP_E_NO_USER;
    else
        Status = UmpCheckCallerForUser(&Caller, User);

    if (SUCCEEDED(Status))
        Status = UmpQueryToken(Token, TokenUser, (PVOID *)&Owner);

    if (SUCCEEDED(Status))
    {
        *Allowed = EqualSid(Owner->User.Sid, User->User->User.Sid) != FALSE;
        LocalFree(Owner);
    }

    UmpFreeUsers(&List);
    UmpFreeCaller(&Caller);
    return Status;
}

/* Shared body of the two impersonation token requests */
static
HRESULT
UmpImpersonationTokenForContext(
    _In_ HANDLE Token,
    _In_ ULONG64 Context,
    _In_ ACCESS_MASK Access,
    _Out_ PHANDLE Result)
{
    UMP_USER_LIST List;
    PTOKEN_USER Owner;
    PUMP_USER SessionUser;
    PUMP_USER User;
    ULONG SessionId;
    HRESULT Status;

    if (!Token)
        return E_INVALIDARG;

    if (UmpTokenIsSandboxed(Token))
        return E_ACCESSDENIED;

    Status = UmpQueryToken(Token, TokenUser, (PVOID *)&Owner);
    if (FAILED(Status))
        return Status;

    SessionId = UmpTokenSessionId(Token);
    UmpCollectUsers(&List);

    /* The token has to belong to the user signed in to its session */
    SessionUser = UmpFindUserBySession(&List, SessionId);
    if (!SessionUser)
        Status = HRESULT_FROM_WIN32(ERROR_NO_TOKEN);
    else if (!EqualSid(SessionUser->User->User.Sid, Owner->User.Sid))
        Status = E_ACCESSDENIED;

    if (SUCCEEDED(Status))
    {
        User = UmpFindUserByContext(&List, Context);
        if (!User || User->SessionId != SessionId)
            Status = UMP_E_NO_USER;
        else if (!DuplicateTokenEx(User->Token, Access, NULL, SecurityImpersonation, TokenImpersonation, Result))
            Status = UmpLastError();
    }

    UmpFreeUsers(&List);
    LocalFree(Owner);
    return Status;
}

HRESULT
WINAPI
UMgrGetImpersonationTokenForContext(
    _In_ HANDLE Token,
    _In_ ULONG64 Context,
    _Out_ PHANDLE ImpersonationToken)
{
    UMP_CALLER Caller;
    HRESULT Status;

    if (!ImpersonationToken)
        return UMP_E_NULL_REF;

    *ImpersonationToken = NULL;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (Caller.AppContainer)
        Status = E_ACCESSDENIED;
    else if (!Caller.Impersonate)
        Status = UMP_E_NO_PRIVILEGE;
    else
        Status = UmpImpersonationTokenForContext(Token,
                                                 Context,
                                                 GENERIC_READ | WRITE_DAC | TOKEN_IMPERSONATE,
                                                 ImpersonationToken);

    UmpFreeCaller(&Caller);
    return Status;
}

HRESULT
WINAPI
UMgrGetStandardAccessImpersonationTokenForContext(
    _In_ HANDLE Token,
    _In_ ULONG64 Context,
    _Out_ PHANDLE ImpersonationToken)
{
    UMP_CALLER Caller;
    HRESULT Status;

    if (!ImpersonationToken)
        return UMP_E_NULL_REF;

    *ImpersonationToken = NULL;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (!Caller.Impersonate || !Caller.Tcb)
        Status = UMP_E_NO_PRIVILEGE;
    else
        Status = UmpImpersonationTokenForContext(Token,
                                                 Context,
                                                 TOKEN_READ | TOKEN_IMPERSONATE | TOKEN_DUPLICATE,
                                                 ImpersonationToken);

    UmpFreeCaller(&Caller);
    return Status;
}

static
BOOLEAN
UmpValidCapabilities(
    _In_ PSECURITY_CAPABILITIES Capabilities)
{
    ULONG Index;

    if (!Capabilities->AppContainerSid || !IsValidSid(Capabilities->AppContainerSid))
        return FALSE;

    if (Capabilities->CapabilityCount && !Capabilities->Capabilities)
        return FALSE;

    for (Index = 0; Index < Capabilities->CapabilityCount; Index++)
    {
        if (!IsValidSid(Capabilities->Capabilities[Index].Sid))
            return FALSE;
    }

    return TRUE;
}

/**
 * @brief Builds an app container token for the user of a context.
 *
 * Without explicit capabilities the app container of Token, or of the
 * caller when Token is NULL, is used.
 */
HRESULT
WINAPI
UMgrGetConstrainedUserToken(
    _In_opt_ HANDLE Token,
    _In_ ULONG64 Context,
    _In_opt_ PSECURITY_CAPABILITIES Capabilities,
    _Out_ PHANDLE ConstrainedToken)
{
    PTOKEN_APPCONTAINER_INFORMATION AppContainer = NULL;
    PTOKEN_GROUPS Groups = NULL;
    SECURITY_CAPABILITIES Derived;
    UMP_USER_LIST List;
    UMP_CALLER Caller;
    PUMP_USER User;
    HANDLE Source;
    HRESULT Status;

    if (!ConstrainedToken)
        return UMP_E_NULL_REF;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (Caller.AppContainer && (Token || Capabilities))
    {
        UmpFreeCaller(&Caller);
        return E_ACCESSDENIED;
    }

    *ConstrainedToken = NULL;

    if (Context == 0)
    {
        Status = E_INVALIDARG;
    }
    else if (Capabilities)
    {
        if (!UmpValidCapabilities(Capabilities))
            Status = E_INVALIDARG;
    }
    else
    {
        Source = Token ? Token : Caller.Token;
        if (!UmpTokenIsAppContainer(Source))
            Status = E_INVALIDARG;

        if (SUCCEEDED(Status))
            Status = UmpQueryToken(Source, TokenAppContainerSid, (PVOID *)&AppContainer);
        if (SUCCEEDED(Status))
            Status = UmpQueryToken(Source, TokenCapabilities, (PVOID *)&Groups);

        if (SUCCEEDED(Status))
        {
            ZeroMemory(&Derived, sizeof(Derived));
            Derived.AppContainerSid = AppContainer->TokenAppContainer;
            Derived.Capabilities = Groups->GroupCount ? Groups->Groups : NULL;
            Derived.CapabilityCount = Groups->GroupCount;
            Capabilities = &Derived;
        }
    }

    if (SUCCEEDED(Status))
    {
        UmpCollectUsers(&List);

        User = UmpFindUserByContext(&List, Context);
        if (!User)
            Status = UMP_E_NO_USER;
        else
            Status = UmpCheckCallerForUser(&Caller, User);

        if (SUCCEEDED(Status) &&
            !CreateAppContainerToken(User->Token, Capabilities, ConstrainedToken))
        {
            *ConstrainedToken = NULL;
            Status = UmpLastError();
        }

        UmpFreeUsers(&List);
    }

    if (Groups)
        LocalFree(Groups);
    if (AppContainer)
        LocalFree(AppContainer);

    UmpFreeCaller(&Caller);
    return Status;
}

static
HRESULT
UmpDenyAppContainer(VOID)
{
    UMP_CALLER Caller;
    HRESULT Status;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (Caller.AppContainer)
        Status = E_ACCESSDENIED;

    UmpFreeCaller(&Caller);
    return Status;
}

/**
 * @brief Opens a process for the caller.
 *
 * The service opens it after the same checks, the handle is opened here
 * with the caller's own rights.
 */
HRESULT
WINAPI
UMgrOpenProcessHandleForAccess(
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG ProcessId,
    _Out_ PHANDLE Process)
{
    HRESULT Status;

    if (!Process)
        return UMP_E_NULL_REF;

    Status = UmpDenyAppContainer();
    if (FAILED(Status))
        return Status;

    *Process = OpenProcess(DesiredAccess, FALSE, ProcessId);
    if (!*Process)
        return UmpLastError();

    return S_OK;
}

HRESULT
WINAPI
UMgrOpenProcessTokenForQuery(
    _In_ ULONG ProcessId,
    _Out_ PHANDLE Token)
{
    HANDLE Process;
    HRESULT Status = S_OK;

    if (!Token)
        return UMP_E_NULL_REF;

    Status = UmpDenyAppContainer();
    if (FAILED(Status))
        return Status;

    *Token = NULL;

    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
    if (!Process)
        return UmpLastError();

    if (!OpenProcessToken(Process, TOKEN_QUERY, Token))
    {
        *Token = NULL;
        Status = UmpLastError();
    }

    CloseHandle(Process);
    return Status;
}

HRESULT
WINAPI
UMgrFreeUserCredentials(
    _In_opt_ PUMGR_USER_CREDENTIALS Credentials)
{
    if (!Credentials)
        return E_FAIL;

    if (Credentials->Serialization)
    {
        SecureZeroMemory(Credentials->Serialization, Credentials->SerializationSize);
        LocalFree(Credentials->Serialization);
    }

    LocalFree(Credentials);
    return S_OK;
}

/*
 * Requests below change or read state kept by the User Manager service.
 * They return the service refusal for callers it turns away, and the
 * missing service status otherwise; none of them reports success.
 */

HRESULT
WINAPI
UMgrChangeSessionActiveShellUser(
    _In_ ULONG SessionId,
    _In_ ULONG64 Context)
{
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(Context);

    return UmpServiceOnly(TRUE, TRUE);
}

HRESULT
WINAPI
UMgrChangeSessionUserToken(
    _In_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(Token);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrInformFlags(
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrInformUserLogon(
    _In_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(Token);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrInformUserLogoff(
    _In_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(Token);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrInformSecondaryUserLogon(
    _In_ HANDLE Token,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Token);
    UNREFERENCED_PARAMETER(Flags);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrInformSecondaryUserLogoff(
    _In_ HANDLE Token,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Token);
    UNREFERENCED_PARAMETER(Flags);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrLaunchShell(
    _Out_ PHANDLE Process)
{
    UNREFERENCED_PARAMETER(Process);

    return UmpServiceOnly(TRUE, FALSE);
}

HRESULT
WINAPI
UMgrLaunchShellInfrastructureHost(
    _In_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(Token);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrSetShellInformation(
    _In_ HANDLE Information)
{
    UNREFERENCED_PARAMETER(Information);

    return UmpServiceOnly(TRUE, FALSE);
}

HRESULT
WINAPI
UMgrQueryDefaultAccountToken(
    _Out_ PHANDLE Token)
{
    UNREFERENCED_PARAMETER(Token);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrQuerySessionVirtualAccountToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE Token)
{
    UNREFERENCED_PARAMETER(SessionId);

    if (!Token)
        return UMP_E_NULL_REF;

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrGetCachedCredentials(
    _In_ PSID Sid,
    _Out_ PUMGR_USER_CREDENTIALS *Credentials)
{
    UNREFERENCED_PARAMETER(Sid);
    UNREFERENCED_PARAMETER(Credentials);

    return UmpServiceOnly(FALSE, TRUE);
}

HRESULT
WINAPI
UMgrSetCachedCredentials(
    _In_ ULONG Flags,
    _In_ PSID Sid,
    _In_ PUMGR_USER_CREDENTIALS Credentials)
{
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Sid);
    UNREFERENCED_PARAMETER(Credentials);

    return UmpServiceOnly(FALSE, TRUE);
}

/**
 * @brief Logon through the service on behalf of a TCB caller.
 *
 * The first five parameters follow LsaLogonUser; the rest are never read.
 */
HRESULT
WINAPI
UMgrLogonUser(
    _In_ PVOID OriginName,
    _In_ ULONG LogonType,
    _In_ ULONG AuthenticationPackage,
    _In_ PVOID AuthenticationInformation,
    _In_ ULONG AuthenticationInformationLength,
    _In_opt_ PVOID Arg6,
    _In_opt_ PVOID Arg7,
    _In_ ULONG Arg8,
    _In_ ULONG Arg9,
    _In_ ULONG Arg10,
    _In_opt_ PVOID Arg11,
    _In_opt_ PVOID Arg12,
    _In_opt_ PVOID Arg13,
    _In_opt_ PVOID Arg14,
    _In_opt_ PVOID Arg15,
    _In_opt_ PVOID Arg16,
    _In_opt_ PVOID Arg17,
    _In_opt_ PVOID Arg18)
{
    UNREFERENCED_PARAMETER(OriginName);
    UNREFERENCED_PARAMETER(LogonType);
    UNREFERENCED_PARAMETER(AuthenticationPackage);
    UNREFERENCED_PARAMETER(AuthenticationInformation);
    UNREFERENCED_PARAMETER(AuthenticationInformationLength);
    UNREFERENCED_PARAMETER(Arg6);
    UNREFERENCED_PARAMETER(Arg7);
    UNREFERENCED_PARAMETER(Arg8);
    UNREFERENCED_PARAMETER(Arg9);
    UNREFERENCED_PARAMETER(Arg10);
    UNREFERENCED_PARAMETER(Arg11);
    UNREFERENCED_PARAMETER(Arg12);
    UNREFERENCED_PARAMETER(Arg13);
    UNREFERENCED_PARAMETER(Arg14);
    UNREFERENCED_PARAMETER(Arg15);
    UNREFERENCED_PARAMETER(Arg16);
    UNREFERENCED_PARAMETER(Arg17);
    UNREFERENCED_PARAMETER(Arg18);

    return UmpServiceOnly(FALSE, TRUE);
}

/*
 * The service rejects the default sign in account and local user
 * connection requests with E_UNEXPECTED for every caller.
 */

HRESULT
WINAPI
UMgrGetDefaultSignInAccount(VOID)
{
    return E_UNEXPECTED;
}

HRESULT
WINAPI
UMgrClearDefaultSignInAccount(VOID)
{
    return E_UNEXPECTED;
}

HRESULT
WINAPI
UMgrConnectLocalUser(
    _In_ PCWSTR UserName,
    _In_ REFGUID ConnectionId,
    _In_reads_bytes_(DataSize) PUCHAR Data,
    _In_ ULONG DataSize)
{
    UNREFERENCED_PARAMETER(ConnectionId);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(DataSize);

    if (!UserName)
        return UMP_E_NULL_REF;

    return E_UNEXPECTED;
}

HRESULT
WINAPI
UMgrDisconnectLocalUser(
    _In_ REFGUID ConnectionId,
    _In_reads_bytes_(DataSize) PUCHAR Data,
    _In_ ULONG DataSize,
    _In_ PCWSTR UserName,
    _In_ PCWSTR DomainName)
{
    UNREFERENCED_PARAMETER(ConnectionId);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(DataSize);

    if (!UserName || !DomainName)
        return UMP_E_NULL_REF;

    return E_UNEXPECTED;
}
