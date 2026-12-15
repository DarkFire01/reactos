/*
 * PROJECT:     ReactOS winsta.dll
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Session functions served by the Local Session Manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winsta.h"

#include <winnls.h>
#include <rpc.h>
#include <winsta_undoc.h>

#include "lsmapi_c.h"
#include "rcmclient.h"

/* How long a call waits for the session manager to come up */
#define LSM_READY_TIMEOUT       30000

/* A WinStationReset that waits gives the session this long to go away */
#define LSM_RESET_WAIT_TIMEOUT  120000

#define LSM_SERVER_TAG          0x5673534C

/* What WinStationOpenServerW hands out. Only the local server is known. */
typedef struct _LSM_SERVER
{
    ULONG Tag;
} LSM_SERVER, *PLSM_SERVER;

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
DWORD
LsmErrorFromResult(
    _In_ HRESULT Result)
{
    if (SUCCEEDED(Result))
        return ERROR_SUCCESS;

    if (HRESULT_FACILITY(Result) == FACILITY_WIN32)
        return HRESULT_CODE(Result);

    switch (Result)
    {
        case E_OUTOFMEMORY:
            return ERROR_NOT_ENOUGH_MEMORY;

        case E_HANDLE:
            return ERROR_INVALID_HANDLE;

        case E_NOTIMPL:
            return ERROR_CALL_NOT_IMPLEMENTED;

        default:
            break;
    }

    /* NTSTATUS values carried in an HRESULT */
    if (Result & FACILITY_NT_BIT)
        return RtlNtStatusToDosError(Result & ~FACILITY_NT_BIT);

    return (DWORD)Result;
}

static
BOOLEAN
LsmFail(
    _In_ DWORD Error)
{
    SetLastError(Error);
    return FALSE;
}

static
BOOLEAN
LsmFinish(
    _In_ HRESULT Result)
{
    DWORD Error = LsmErrorFromResult(Result);

    SetLastError(Error);
    return Error == ERROR_SUCCESS;
}

static
ULONG
LsmResolveSession(
    _In_ ULONG SessionId)
{
    if (SessionId == LOGONID_CURRENT)
        return NtCurrentTeb()->Peb->SessionId;

    return SessionId;
}

/* Gives the session manager time to come up if it is on its way */
static
VOID
LsmWaitForReady(VOID)
{
    HANDLE Event;

    Event = OpenEventW(SYNCHRONIZE, FALSE, LSM_READY_EVENT_NAME);
    if (!Event)
        return;

    if (WaitForSingleObject(Event, LSM_READY_TIMEOUT) == WAIT_TIMEOUT)
        WARN("the session manager did not signal it is ready\n");

    CloseHandle(Event);
}

DWORD
LsmCheckServer(
    _In_opt_ HANDLE hServer)
{
    PLSM_SERVER Server = hServer;

    if (Server && Server->Tag != LSM_SERVER_TAG)
        return ERROR_INVALID_HANDLE;

    return ERROR_SUCCESS;
}

static
DWORD
LsmBind(
    _In_opt_ HANDLE hServer,
    _Out_ RPC_BINDING_HANDLE *Binding)
{
    RPC_WSTR StringBinding = NULL;
    RPC_STATUS Status;

    *Binding = NULL;

    Status = LsmCheckServer(hServer);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = RpcStringBindingComposeW(NULL,
                                      (RPC_WSTR)LSM_RPC_PROTSEQ,
                                      NULL,
                                      (RPC_WSTR)LSM_RPC_ENDPOINT,
                                      NULL,
                                      &StringBinding);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcBindingFromStringBindingW(StringBinding, Binding);
    RpcStringFreeW(&StringBinding);
    if (Status != RPC_S_OK)
        return Status;

    LsmWaitForReady();
    return ERROR_SUCCESS;
}

static
VOID
LsmUnbind(
    _Inout_ RPC_BINDING_HANDLE *Binding)
{
    if (*Binding)
        RpcBindingFree(Binding);
}

static
HRESULT
LsmOpenSession(
    _In_ RPC_BINDING_HANDLE Binding,
    _In_ ULONG SessionId,
    _Out_ SESSION_HANDLE *Session)
{
    HRESULT Result;

    *Session = NULL;

    RpcTryExcept
    {
        Result = RpcOpenSession(Binding, (LONG)SessionId, Session);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    return Result;
}

static
VOID
LsmCloseSession(
    _Inout_ SESSION_HANDLE *Session)
{
    if (!*Session)
        return;

    RpcTryExcept
    {
        RpcCloseSession(Session);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        RpcSsDestroyClientContext(Session);
    }
    RpcEndExcept;
}

/* Every session the manager has, as level 1 entries */
static
HRESULT
LsmEnumerate(
    _In_ RPC_BINDING_HANDLE Binding,
    _Out_ PSESSIONENUM *Result,
    _Out_ PULONG Count)
{
    ENUM_HANDLE Enum = NULL;
    HRESULT Status;

    *Result = NULL;
    *Count = 0;

    RpcTryExcept
    {
        Status = RpcOpenEnum(Binding, &Enum);
        if (SUCCEEDED(Status))
            Status = RpcGetEnumResult(Enum, Result, 1, Count);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Enum)
    {
        RpcTryExcept
        {
            RpcCloseEnum(&Enum);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            RpcSsDestroyClientContext(&Enum);
        }
        RpcEndExcept;
    }

    return Status;
}

HANDLE
WINAPI
WinStationOpenServerW(
    _In_opt_ PWSTR ServerName)
{
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD Length = ARRAYSIZE(Computer);
    PLSM_SERVER Server;
    PCWSTR Name = ServerName;

    if (Name && Name[0] == L'\\' && Name[1] == L'\\')
        Name += 2;

    /* Remote servers need the named pipe endpoint of a terminal server */
    if (Name && *Name &&
        (!GetComputerNameW(Computer, &Length) || _wcsicmp(Name, Computer)))
    {
        FIXME("remote server %s is not supported\n", debugstr_w(ServerName));
        SetLastError(ERROR_NOT_SUPPORTED);
        return NULL;
    }

    Server = LocalAlloc(LMEM_ZEROINIT, sizeof(*Server));
    if (!Server)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    Server->Tag = LSM_SERVER_TAG;
    return Server;
}

HANDLE
WINAPI
WinStationOpenServerA(
    _In_opt_ PSTR ServerName)
{
    PWSTR Name = NULL;
    HANDLE Server;
    int Length;

    if (ServerName)
    {
        Length = MultiByteToWideChar(CP_ACP, 0, ServerName, -1, NULL, 0);
        Name = LocalAlloc(LMEM_FIXED, Length * sizeof(WCHAR));
        if (!Name)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
        MultiByteToWideChar(CP_ACP, 0, ServerName, -1, Name, Length);
    }

    Server = WinStationOpenServerW(Name);
    if (Name)
        LocalFree(Name);
    return Server;
}

BOOLEAN
WINAPI
WinStationCloseServer(
    _In_opt_ HANDLE hServer)
{
    PLSM_SERVER Server = hServer;

    if (Server && Server->Tag == LSM_SERVER_TAG)
    {
        Server->Tag = 0;
        LocalFree(Server);
    }

    return TRUE;
}

BOOLEAN
WINAPI
WinStationFreeMemory(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        LocalFree(Buffer);

    return TRUE;
}

BOOLEAN
WINAPI
WinStationEnumerateW(
    _In_opt_ HANDLE hServer,
    _Out_ PSESSIONIDW *SessionIds,
    _Out_ PULONG Count)
{
    RPC_BINDING_HANDLE Binding;
    PSESSIONENUM Result = NULL;
    PSESSIONIDW Ids, Listeners = NULL;
    ULONG Entries = 0, ListenerCount = 0, Index;
    HRESULT Status;
    DWORD Error;

    if (!SessionIds || !Count)
        return LsmFail(ERROR_INVALID_PARAMETER);

    *SessionIds = NULL;
    *Count = 0;

    Error = LsmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    Status = LsmEnumerate(Binding, &Result, &Entries);
    LsmUnbind(&Binding);
    if (FAILED(Status))
        return LsmFinish(Status);

    /* Listeners follow the sessions; without TermService there are none */
    RcmEnumerateListeners(hServer, &Listeners, &ListenerCount);

    Ids = LocalAlloc(LMEM_ZEROINIT, max(Entries + ListenerCount, 1) * sizeof(*Ids));
    if (!Ids)
    {
        MIDL_user_free(Result);
        if (Listeners)
            LocalFree(Listeners);
        return LsmFail(ERROR_NOT_ENOUGH_MEMORY);
    }

    for (Index = 0; Index < Entries; Index++)
    {
        Ids[Index].SessionId = (ULONG)Result[Index].Data.SessionEnum_Level1.SessionId;
        Ids[Index].State = (WINSTATIONSTATECLASS)Result[Index].Data.SessionEnum_Level1.State;
        lstrcpynW(Ids[Index].WinStationName,
                  Result[Index].Data.SessionEnum_Level1.Name,
                  ARRAYSIZE(Ids[Index].WinStationName));
    }

    MIDL_user_free(Result);

    if (Listeners)
    {
        RtlCopyMemory(&Ids[Entries], Listeners, ListenerCount * sizeof(*Ids));
        LocalFree(Listeners);
    }

    *SessionIds = Ids;
    *Count = Entries + ListenerCount;
    return LsmFinish(S_OK);
}

BOOLEAN
WINAPI
WinStationEnumerateA(
    _In_opt_ HANDLE hServer,
    _Out_ PSESSIONIDA *SessionIds,
    _Out_ PULONG Count)
{
    PSESSIONIDW Wide = NULL;
    PSESSIONIDA Ids;
    ULONG Entries = 0, Index;

    if (!SessionIds || !Count)
        return LsmFail(ERROR_INVALID_PARAMETER);

    *SessionIds = NULL;
    *Count = 0;

    if (!WinStationEnumerateW(hServer, &Wide, &Entries))
        return FALSE;

    Ids = LocalAlloc(LMEM_ZEROINIT, max(Entries, 1) * sizeof(*Ids));
    if (!Ids)
    {
        LocalFree(Wide);
        return LsmFail(ERROR_NOT_ENOUGH_MEMORY);
    }

    for (Index = 0; Index < Entries; Index++)
    {
        Ids[Index].SessionId = Wide[Index].SessionId;
        Ids[Index].State = Wide[Index].State;
        WideCharToMultiByte(CP_ACP,
                            0,
                            Wide[Index].WinStationName,
                            -1,
                            Ids[Index].WinStationName,
                            sizeof(Ids[Index].WinStationName) - 1,
                            NULL,
                            NULL);
    }

    LocalFree(Wide);

    *SessionIds = Ids;
    *Count = Entries;
    return TRUE;
}

/* The indexed enumeration is gone since Vista */
BOOLEAN
WINAPI
WinStationEnumerate_IndexedW(
    _In_opt_ HANDLE hServer,
    _Inout_ PULONG Entries,
    _Out_ PVOID Buffer,
    _Inout_ PULONG ByteCount,
    _Inout_ PULONG Index)
{
    UNREFERENCED_PARAMETER(hServer);
    UNREFERENCED_PARAMETER(Entries);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(ByteCount);
    UNREFERENCED_PARAMETER(Index);

    return LsmFail(ERROR_INVALID_FUNCTION);
}

BOOLEAN
WINAPI
WinStationEnumerate_IndexedA(
    _In_opt_ HANDLE hServer,
    _Inout_ PULONG Entries,
    _Out_ PVOID Buffer,
    _Inout_ PULONG ByteCount,
    _Inout_ PULONG Index)
{
    UNREFERENCED_PARAMETER(hServer);
    UNREFERENCED_PARAMETER(Entries);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(ByteCount);
    UNREFERENCED_PARAMETER(Index);

    return LsmFail(ERROR_INVALID_FUNCTION);
}

BOOLEAN
WINAPI
WinStationGetSessionIds(
    _In_ ULONG Filter,
    _Out_writes_(*Count) PULONG SessionIds,
    _Inout_ PULONG Count)
{
    RPC_BINDING_HANDLE Binding;
    LONG *Ids = NULL;
    ULONG Room, Index;
    HRESULT Status;
    DWORD Error;

    if (!SessionIds || !Count || !*Count)
        return LsmFail(ERROR_INVALID_PARAMETER);

    Room = *Count;
    *Count = 0;
    RtlZeroMemory(SessionIds, Room * sizeof(*SessionIds));

    Error = LsmBind(NULL, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    RpcTryExcept
    {
        Status = RpcGetSessionIds(Binding, (SESSION_FILTER)Filter, Room, &Ids, Count);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    LsmUnbind(&Binding);

    Error = LsmErrorFromResult(Status);
    if ((Error == ERROR_SUCCESS || Error == ERROR_MORE_DATA) && *Count)
    {
        if (Ids && *Count <= Room)
        {
            for (Index = 0; Index < *Count; Index++)
                SessionIds[Index] = (ULONG)Ids[Index];
        }
        else
        {
            Error = ERROR_INVALID_DATA;
            *Count = 0;
        }
    }

    MIDL_user_free(Ids);
    SetLastError(Error);
    return Error == ERROR_SUCCESS;
}

BOOLEAN
WINAPI
WinStationNameFromLogonIdW(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_writes_(WINSTATIONNAME_LENGTH + 1) PWSTR WinStationName)
{
    RPC_BINDING_HANDLE Binding;
    SESSION_HANDLE Session;
    PWSTR Name = NULL;
    HRESULT Status;
    DWORD Error;

    if (!WinStationName)
        return LsmFail(ERROR_INVALID_PARAMETER);

    if (SessionId == LOGONID_CURRENT && hServer)
        return LsmFail(ERROR_INVALID_PARAMETER);
    SessionId = LsmResolveSession(SessionId);

    if (SessionId >= WINSTA_LISTENER_ID_BASE)
    {
        SESSIONIDW Listener;

        Status = RcmFindListener(hServer, SessionId, &Listener);
        if (SUCCEEDED(Status))
            lstrcpynW(WinStationName, Listener.WinStationName, WINSTATIONNAME_LENGTH);

        return LsmFinish(Status);
    }

    Error = LsmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    Status = LsmOpenSession(Binding, SessionId, &Session);
    if (SUCCEEDED(Status))
    {
        RpcTryExcept
        {
            Status = RpcGetTerminalName(Session, &Name);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = HRESULT_FROM_WIN32(RpcExceptionCode());
        }
        RpcEndExcept;

        LsmCloseSession(&Session);
    }

    LsmUnbind(&Binding);

    if (SUCCEEDED(Status))
        lstrcpynW(WinStationName, Name ? Name : L"", WINSTATIONNAME_LENGTH + 1);

    MIDL_user_free(Name);
    return LsmFinish(Status);
}

/* Gone since Vista like the other ANSI query functions */
BOOLEAN
WINAPI
WinStationNameFromLogonIdA(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_ PSTR WinStationName)
{
    UNREFERENCED_PARAMETER(hServer);
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(WinStationName);

    return LsmFail(ERROR_INVALID_FUNCTION);
}

BOOLEAN
WINAPI
WinStationDisconnect(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ BOOLEAN bWait)
{
    RPC_BINDING_HANDLE Binding;
    SESSION_HANDLE Session;
    HRESULT Status;
    DWORD Error;

    UNREFERENCED_PARAMETER(bWait);

    SessionId = LsmResolveSession(SessionId);

    Error = LsmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    Status = LsmOpenSession(Binding, SessionId, &Session);
    if (SUCCEEDED(Status))
    {
        RpcTryExcept
        {
            Status = RpcDisconnect(Session);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = HRESULT_FROM_WIN32(RpcExceptionCode());
        }
        RpcEndExcept;

        LsmCloseSession(&Session);
    }

    LsmUnbind(&Binding);
    return LsmFinish(Status);
}

BOOLEAN
WINAPI
WinStationReset(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ BOOLEAN bWait)
{
    RPC_BINDING_HANDLE Binding;
    SESSION_HANDLE Session;
    HRESULT Status;
    DWORD Error;

    SessionId = LsmResolveSession(SessionId);

    Error = LsmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    Status = LsmOpenSession(Binding, SessionId, &Session);
    if (SUCCEEDED(Status))
    {
        RpcTryExcept
        {
            Status = RpcLogoff(Session);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = HRESULT_FROM_WIN32(RpcExceptionCode());
        }
        RpcEndExcept;

        LsmCloseSession(&Session);
    }

    if (SUCCEEDED(Status) && bWait)
    {
        RpcTryExcept
        {
            Status = RpcWaitForSessionState(Binding, (LONG)SessionId, State_Down, LSM_RESET_WAIT_TIMEOUT);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = HRESULT_FROM_WIN32(RpcExceptionCode());
        }
        RpcEndExcept;
    }

    LsmUnbind(&Binding);
    return LsmFinish(Status);
}

static
HRESULT
LsmQueryWinStationInformation(
    _In_ RPC_BINDING_HANDLE Binding,
    _In_ ULONG SessionId,
    _Out_ PWINSTATIONINFORMATION Information)
{
    LSMSESSIONINFORMATION Info;
    HRESULT Status;

    RtlZeroMemory(&Info, sizeof(Info));
    RtlZeroMemory(Information, sizeof(*Information));

    RpcTryExcept
    {
        Status = RpcGetSessionInformation(Binding, (LONG)SessionId, &Info);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    if (SUCCEEDED(Status))
    {
        Information->ConnectState = (WINSTATIONSTATECLASS)Info.SessionState;
        Information->LogonId = SessionId;
        Information->ConnectTime.QuadPart = Info.ConnectTime;
        Information->DisconnectTime.QuadPart = Info.DisconnectTime;
        Information->LogonTime.QuadPart = Info.LogonTime;
        if (Info.pszTerminalName)
            lstrcpynW(Information->WinStationName, Info.pszTerminalName, ARRAYSIZE(Information->WinStationName));
        if (Info.pszDomain)
            lstrcpynW(Information->Domain, Info.pszDomain, ARRAYSIZE(Information->Domain));
        if (Info.pszUserName)
            lstrcpynW(Information->UserName, Info.pszUserName, ARRAYSIZE(Information->UserName));
        NtQuerySystemTime(&Information->CurrentTime);
    }

    MIDL_user_free(Info.pszUserName);
    MIDL_user_free(Info.pszDomain);
    MIDL_user_free(Info.pszTerminalName);
    return Status;
}

static
HRESULT
LsmQueryUserToken(
    _In_ RPC_BINDING_HANDLE Binding,
    _In_ ULONG SessionId,
    _Inout_ PWINSTATIONUSERTOKEN UserToken)
{
    ULONGLONG Token = 0;
    HRESULT Status;

    RpcTryExcept
    {
        Status = RpcGetUserToken(Binding, (LONG)SessionId, &Token);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    if (SUCCEEDED(Status))
        UserToken->UserToken = (HANDLE)(ULONG_PTR)Token;

    return Status;
}

/* Classes that also accept a listener id */
static
BOOLEAN
LsmIsPublicClass(
    _In_ ULONG InfoClass)
{
    switch (InfoClass)
    {
        case 1:
        case 2:
        case 3:
        case 4:
        case 6:
        case 7:
        case 8:
        case 20:
        case 25:
        case 28:
        case 29:
        case 39:
        case 40:
        case 41:
        case 42:
            return TRUE;

        default:
            return FALSE;
    }
}

/* A listener only knows its name and whether it listens, the rest reads as zero */
static
BOOLEAN
LsmQueryListener(
    _In_opt_ HANDLE hServer,
    _In_ ULONG ListenerId,
    _In_ ULONG InfoClass,
    _Out_writes_bytes_(InformationLength) PVOID Information,
    _In_ ULONG InformationLength,
    _Out_ PULONG ReturnLength)
{
    PWINSTATIONINFORMATION Info = Information;
    SESSIONIDW Listener;
    HRESULT Status;

    if (InfoClass == WinStationInformationEx || InfoClass == 39)
    {
        FIXME("class %lu is not supported for listeners\n", InfoClass);
        return LsmFail(ERROR_INVALID_FUNCTION);
    }

    if (InfoClass != WinStationInformation)
    {
        RtlZeroMemory(Information, InformationLength);
        *ReturnLength = InformationLength;
        return LsmFinish(S_OK);
    }

    if (InformationLength < sizeof(*Info))
        return LsmFail(ERROR_INVALID_PARAMETER);

    RtlZeroMemory(Info, sizeof(*Info));

    Status = RcmFindListener(hServer, ListenerId, &Listener);
    if (FAILED(Status))
        return LsmFinish(Status);

    lstrcpynW(Info->WinStationName, Listener.WinStationName, WINSTATIONNAME_LENGTH);
    Info->ConnectState = Listener.State;
    *ReturnLength = sizeof(*Info);
    return LsmFinish(S_OK);
}

/* https://learn.microsoft.com/en-us/previous-versions/aa383827(v=vs.85) */
BOOLEAN
WINAPI
WinStationQueryInformationW(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ WINSTATIONINFOCLASS WinStationInformationClass,
    _Out_writes_bytes_(InformationLength) PVOID Information,
    _In_ ULONG InformationLength,
    _Out_ PULONG ReturnLength)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;
    ULONG Needed;
    DWORD Error;

    if (!Information || !ReturnLength)
        return LsmFail(ERROR_INVALID_PARAMETER);

    *ReturnLength = 0;
    SessionId = LsmResolveSession(SessionId);

    if (SessionId >= WINSTA_LISTENER_ID_BASE &&
        LsmIsPublicClass((ULONG)WinStationInformationClass))
    {
        return LsmQueryListener(hServer,
                                SessionId,
                                (ULONG)WinStationInformationClass,
                                Information,
                                InformationLength,
                                ReturnLength);
    }

    switch ((ULONG)WinStationInformationClass)
    {
        case WinStationClient:
            Status = RcmQueryClientData(hServer, SessionId, Information, InformationLength, ReturnLength);
            return LsmFinish(Status);

        case WinStationRemoteAddress:
            Status = RcmQueryRemoteAddress(hServer, SessionId, Information, InformationLength, ReturnLength);
            return LsmFinish(Status);

        case WinStationInformation:
            Needed = sizeof(WINSTATIONINFORMATION);
            break;

        case WinStationUserToken:
            Needed = sizeof(WINSTATIONUSERTOKEN);
            break;

        default:
            FIXME("class %lu is not supported\n", (ULONG)WinStationInformationClass);
            return LsmFail(ERROR_INVALID_FUNCTION);
    }

    if (InformationLength < Needed)
        return LsmFail(ERROR_INSUFFICIENT_BUFFER);

    Error = LsmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    if ((ULONG)WinStationInformationClass == WinStationInformation)
        Status = LsmQueryWinStationInformation(Binding, SessionId, Information);
    else
        Status = LsmQueryUserToken(Binding, SessionId, Information);

    LsmUnbind(&Binding);

    if (SUCCEEDED(Status))
        *ReturnLength = Needed;

    return LsmFinish(Status);
}

/* Gone since Vista */
BOOLEAN
WINAPI
WinStationQueryInformationA(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ WINSTATIONINFOCLASS WinStationInformationClass,
    _Out_writes_bytes_(InformationLength) PVOID Information,
    _In_ ULONG InformationLength,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(hServer);
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(WinStationInformationClass);
    UNREFERENCED_PARAMETER(Information);
    UNREFERENCED_PARAMETER(InformationLength);
    UNREFERENCED_PARAMETER(ReturnLength);

    return LsmFail(ERROR_INVALID_FUNCTION);
}

/**
 * @brief
 * Has the session manager start a new session that is not attached to any
 * terminal. smss starts csrss and InitialCommand, or winlogon, in it.
 */
BOOLEAN
WINAPI
WinStationPreCreateGlassReplacementSessionEx(
    _In_opt_ PCWSTR InitialCommand,
    _In_ LONG ReconnectTargetId,
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId)
{
    LSM_CREATE_SESSION_INFO Info;
    RPC_BINDING_HANDLE Binding;
    PWSTR Command = NULL;
    LONG NewId = -1;
    GUID ActivityId;
    DWORD Length = 0;
    HRESULT Status;
    DWORD Error;

    if (!SessionId)
        return LsmFail(ERROR_INVALID_PARAMETER);

    RtlZeroMemory(&Info, sizeof(Info));
    Info.Version = 1;

    if (InitialCommand)
    {
        Length = ExpandEnvironmentStringsW(InitialCommand, NULL, 0);
        if (!Length || Length > MAXWORD / sizeof(WCHAR))
            return LsmFail(Length ? ERROR_INVALID_PARAMETER : GetLastError());

        Command = LocalAlloc(LMEM_ZEROINIT, Length * sizeof(WCHAR));
        if (!Command)
            return LsmFail(ERROR_NOT_ENOUGH_MEMORY);

        if (!ExpandEnvironmentStringsW(InitialCommand, Command, Length))
        {
            Error = GetLastError();
            LocalFree(Command);
            return LsmFail(Error);
        }

        Info.InitialCommand = Command;
        Info.InitialCommandLength = (USHORT)(Length * sizeof(WCHAR));
    }

    Error = LsmBind(NULL, &Binding);
    if (Error != ERROR_SUCCESS)
    {
        if (Command)
            LocalFree(Command);
        return LsmFail(Error);
    }

    RpcTryExcept
    {
        Status = RpcCreateSession(Binding,
                                  &Info,
                                  Timeout ? LsmCreateWaitConnected : LsmCreateWaitNone,
                                  Timeout,
                                  ReconnectTargetId,
                                  &NewId,
                                  &ActivityId);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    LsmUnbind(&Binding);
    if (Command)
        LocalFree(Command);

    if (SUCCEEDED(Status))
        *SessionId = (ULONG)NewId;
    else
        ERR("RpcCreateSession failed, 0x%08lx\n", Status);

    return LsmFinish(Status);
}

BOOLEAN
WINAPI
WinStationPreCreateGlassReplacementSession(
    _In_opt_ PCWSTR InitialCommand,
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId)
{
    return WinStationPreCreateGlassReplacementSessionEx(InitialCommand, -1, Timeout, SessionId);
}

BOOLEAN
WINAPI
WinStationTerminateGlassReplacementSession(
    _In_ ULONG SessionId)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;
    DWORD Error;

    Error = LsmBind(NULL, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    RpcTryExcept
    {
        Status = RpcTerminateSession(Binding, (LONG)SessionId);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    LsmUnbind(&Binding);
    return LsmFinish(Status);
}

/* winlogon tells the session manager it is done with the logon of its session */
BOOLEAN
WINAPI
WinStationReportLoggedOnCompleted(VOID)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;
    DWORD Error;

    Error = LsmBind(NULL, &Binding);
    if (Error != ERROR_SUCCESS)
        return LsmFail(Error);

    RpcTryExcept
    {
        Status = RpcLoggedOnCompleted(Binding);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    if (FAILED(Status))
        WARN("reporting the logon failed, 0x%08lx\n", Status);

    LsmUnbind(&Binding);
    return LsmFinish(Status);
}
