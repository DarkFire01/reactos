/*
 * PROJECT:     ReactOS User Manager Client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Caller and signed in user tracking
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "usermgrcli.h"

HRESULT
UmpLastError(VOID)
{
    DWORD Error = GetLastError();

    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

HRESULT
UmpQueryToken(
    _In_ HANDLE Token,
    _In_ TOKEN_INFORMATION_CLASS Class,
    _Outptr_ PVOID *Buffer)
{
    DWORD Size = 0;
    PVOID Data;
    HRESULT Status;

    *Buffer = NULL;

    if (!GetTokenInformation(Token, Class, NULL, 0, &Size) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        return UmpLastError();
    }

    if (Size == 0)
        return E_UNEXPECTED;

    Data = LocalAlloc(LMEM_FIXED, Size);
    if (!Data)
        return E_OUTOFMEMORY;

    if (!GetTokenInformation(Token, Class, Data, Size, &Size))
    {
        Status = UmpLastError();
        LocalFree(Data);
        return Status;
    }

    *Buffer = Data;
    return S_OK;
}

BOOLEAN
UmpTokenHasPrivilege(
    _In_ HANDLE Token,
    _In_ ULONG Privilege)
{
    PTOKEN_PRIVILEGES Privileges;
    BOOLEAN Found = FALSE;
    ULONG Index;

    if (FAILED(UmpQueryToken(Token, TokenPrivileges, (PVOID *)&Privileges)))
        return FALSE;

    for (Index = 0; Index < Privileges->PrivilegeCount; Index++)
    {
        if (Privileges->Privileges[Index].Luid.LowPart == Privilege &&
            Privileges->Privileges[Index].Luid.HighPart == 0)
        {
            Found = TRUE;
            break;
        }
    }

    LocalFree(Privileges);
    return Found;
}

ULONG
UmpTokenSessionId(
    _In_ HANDLE Token)
{
    ULONG SessionId = 0;
    DWORD Size;

    if (!GetTokenInformation(Token, TokenSessionId, &SessionId, sizeof(SessionId), &Size))
        SessionId = 0;

    return SessionId;
}

BOOLEAN
UmpTokenIsAppContainer(
    _In_ HANDLE Token)
{
    DWORD IsAppContainer = 0;
    DWORD Size;

    if (!GetTokenInformation(Token, TokenIsAppContainer, &IsAppContainer, sizeof(IsAppContainer), &Size))
        return FALSE;

    return IsAppContainer != 0;
}

HRESULT
UmpGetCaller(
    _Out_ PUMP_CALLER Caller)
{
    HRESULT Status;

    ZeroMemory(Caller, sizeof(*Caller));

    /* The service sees the impersonated client, so prefer the thread token */
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Caller->Token))
    {
        if (GetLastError() != ERROR_NO_TOKEN)
            return UmpLastError();

        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Caller->Token))
            return UmpLastError();
    }

    Status = UmpQueryToken(Caller->Token, TokenUser, (PVOID *)&Caller->User);
    if (FAILED(Status))
    {
        UmpFreeCaller(Caller);
        return Status;
    }

    Caller->SessionId = UmpTokenSessionId(Caller->Token);
    Caller->AppContainer = UmpTokenIsAppContainer(Caller->Token);
    Caller->Tcb = UmpTokenHasPrivilege(Caller->Token, UMP_TCB_PRIVILEGE);
    Caller->Impersonate = UmpTokenHasPrivilege(Caller->Token, UMP_IMPERSONATE_PRIVILEGE);
    Caller->LocalSystem = IsWellKnownSid(Caller->User->User.Sid, WinLocalSystemSid) != FALSE;
    return S_OK;
}

VOID
UmpFreeCaller(
    _Inout_ PUMP_CALLER Caller)
{
    if (Caller->Token)
        CloseHandle(Caller->Token);
    if (Caller->User)
        LocalFree(Caller->User);

    ZeroMemory(Caller, sizeof(*Caller));
}

static
BOOLEAN
UmpTokenIsInteractive(
    _In_ HANDLE Token)
{
    PTOKEN_GROUPS Groups;
    BOOLEAN Found = FALSE;
    ULONG Index;

    if (FAILED(UmpQueryToken(Token, TokenGroups, (PVOID *)&Groups)))
        return FALSE;

    for (Index = 0; Index < Groups->GroupCount; Index++)
    {
        if (IsWellKnownSid(Groups->Groups[Index].Sid, WinInteractiveSid))
        {
            Found = TRUE;
            break;
        }
    }

    LocalFree(Groups);
    return Found;
}

/**
 * @brief Derives the user context of an interactive token.
 *
 * The context is the logon session of the unelevated half of the token,
 * so the elevated and filtered tokens of one sign in share it.
 */
HRESULT
UmpGetTokenContext(
    _In_ HANDLE Token,
    _Out_ PULONG64 Context)
{
    TOKEN_ELEVATION_TYPE ElevationType;
    TOKEN_LINKED_TOKEN Linked;
    TOKEN_STATISTICS Statistics;
    HANDLE Source = Token;
    DWORD Size;
    BOOL Result;

    *Context = 0;

    if (!UmpTokenIsInteractive(Token))
        return UMP_E_NO_USER;

    Linked.LinkedToken = NULL;
    if (GetTokenInformation(Token, TokenElevationType, &ElevationType, sizeof(ElevationType), &Size) &&
        ElevationType == TokenElevationTypeFull &&
        GetTokenInformation(Token, TokenLinkedToken, &Linked, sizeof(Linked), &Size))
    {
        Source = Linked.LinkedToken;
    }

    Result = GetTokenInformation(Source, TokenStatistics, &Statistics, sizeof(Statistics), &Size);

    if (Linked.LinkedToken)
        CloseHandle(Linked.LinkedToken);

    if (!Result)
        return UmpLastError();

    if (Statistics.AuthenticationId.LowPart == 0 && Statistics.AuthenticationId.HighPart == 0)
        return UMP_E_NO_USER;

    *Context = ((ULONG64)(ULONG)Statistics.AuthenticationId.HighPart << 32) |
               Statistics.AuthenticationId.LowPart;
    return S_OK;
}

/* Takes ownership of Token */
static
VOID
UmpAddUser(
    _Inout_ PUMP_USER_LIST List,
    _In_ HANDLE Token)
{
    PUMP_USER User;
    ULONG64 Context;

    if (List->Count >= UMP_MAX_USERS ||
        FAILED(UmpGetTokenContext(Token, &Context)) ||
        UmpFindUserByContext(List, Context))
    {
        CloseHandle(Token);
        return;
    }

    User = &List->Users[List->Count];
    if (FAILED(UmpQueryToken(Token, TokenUser, (PVOID *)&User->User)))
    {
        CloseHandle(Token);
        return;
    }

    User->Token = Token;
    User->Context = Context;
    User->SessionId = UmpTokenSessionId(Token);
    List->Count++;
}

static
HANDLE
UmpOpenProcessUserToken(
    _In_ DWORD ProcessId)
{
    HANDLE Process;
    HANDLE Token = NULL;

    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
    if (!Process)
        return NULL;

    if (!OpenProcessToken(Process, TOKEN_QUERY | TOKEN_DUPLICATE, &Token))
        Token = NULL;

    CloseHandle(Process);
    return Token;
}

/**
 * @brief Gathers the signed in users this process can see.
 *
 * The shell of each session stands for its user; the calling process is
 * added last so a caller that cannot open the shell still finds itself.
 */
VOID
UmpCollectUsers(
    _Out_ PUMP_USER_LIST List)
{
    PROCESSENTRY32W Entry;
    HANDLE Snapshot;
    HANDLE Token;
    HWND Shell;
    DWORD ProcessId = 0;

    ZeroMemory(List, sizeof(*List));

    Shell = GetShellWindow();
    if (Shell && GetWindowThreadProcessId(Shell, &ProcessId))
    {
        Token = UmpOpenProcessUserToken(ProcessId);
        if (Token)
            UmpAddUser(List, Token);
    }

    /* Shells of the other sessions; explorer is the default shell */
    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot != INVALID_HANDLE_VALUE)
    {
        Entry.dwSize = sizeof(Entry);
        if (Process32FirstW(Snapshot, &Entry))
        {
            do
            {
                if (Entry.th32ProcessID != ProcessId &&
                    _wcsicmp(Entry.szExeFile, L"explorer.exe") == 0)
                {
                    Token = UmpOpenProcessUserToken(Entry.th32ProcessID);
                    if (Token)
                        UmpAddUser(List, Token);
                }
            } while (Process32NextW(Snapshot, &Entry));
        }

        CloseHandle(Snapshot);
    }

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Token))
        UmpAddUser(List, Token);
}

VOID
UmpFreeUsers(
    _Inout_ PUMP_USER_LIST List)
{
    ULONG Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        CloseHandle(List->Users[Index].Token);
        LocalFree(List->Users[Index].User);
    }

    List->Count = 0;
}

PUMP_USER
UmpFindUserByContext(
    _In_ PUMP_USER_LIST List,
    _In_ ULONG64 Context)
{
    ULONG Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (List->Users[Index].Context == Context)
            return &List->Users[Index];
    }

    return NULL;
}

PUMP_USER
UmpFindUserBySid(
    _In_ PUMP_USER_LIST List,
    _In_ PSID Sid,
    _In_ ULONG SessionId)
{
    ULONG Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (List->Users[Index].SessionId == SessionId &&
            EqualSid(List->Users[Index].User->User.Sid, Sid))
        {
            return &List->Users[Index];
        }
    }

    return NULL;
}

PUMP_USER
UmpFindUserBySession(
    _In_ PUMP_USER_LIST List,
    _In_ ULONG SessionId)
{
    ULONG Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (List->Users[Index].SessionId == SessionId)
            return &List->Users[Index];
    }

    return NULL;
}

/**
 * @brief Checks that a caller may see a user.
 *
 * Unprivileged callers only see their own user in their own session, and
 * any other user looks absent to them.
 */
HRESULT
UmpCheckCallerForUser(
    _In_ PUMP_CALLER Caller,
    _In_ PUMP_USER User)
{
    if (Caller->Tcb || Caller->LocalSystem)
        return S_OK;

    /* Session 0 is the service session */
    if (Caller->SessionId != 0 && Caller->SessionId != User->SessionId)
        return UMP_E_NO_USER;

    if (!EqualSid(Caller->User->User.Sid, User->User->User.Sid))
        return UMP_E_NO_USER;

    return S_OK;
}

/**
 * @brief Duplicates a user token the way the service hands it out.
 *
 * TCB callers get a primary token, everyone else an identification level
 * impersonation token.
 */
HRESULT
UmpDuplicateForCaller(
    _In_ PUMP_CALLER Caller,
    _In_ PUMP_USER User,
    _Out_ PHANDLE Token)
{
    if (!DuplicateTokenEx(User->Token,
                          MAXIMUM_ALLOWED,
                          NULL,
                          Caller->Tcb ? SecurityImpersonation : SecurityIdentification,
                          Caller->Tcb ? TokenPrimary : TokenImpersonation,
                          Token))
    {
        *Token = NULL;
        return UmpLastError();
    }

    return S_OK;
}

/**
 * @brief Answers a request only the User Manager service can carry out.
 *
 * Callers the service would turn away get its refusal, the rest get the
 * status the client returns when the service endpoint is missing.
 */
HRESULT
UmpServiceOnly(
    _In_ BOOLEAN DenyAppContainer,
    _In_ BOOLEAN RequireTcb)
{
    UMP_CALLER Caller;
    HRESULT Status;

    Status = UmpGetCaller(&Caller);
    if (FAILED(Status))
        return Status;

    if (DenyAppContainer && Caller.AppContainer)
        Status = E_ACCESSDENIED;
    else if (RequireTcb && !Caller.Tcb)
        Status = UMP_E_NO_PRIVILEGE;
    else
        Status = UMP_E_NO_SERVICE;

    UmpFreeCaller(&Caller);
    return Status;
}
