/*
 * PROJECT:     ReactOS winsta.dll
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls into the Remote Connection Manager (TermService)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winsta.h"

#include <rpc.h>
#include <winsta_undoc.h>

#include "termsrv_c.h"
#include "rcmclient.h"

static
DWORD
RcmBind(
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
                                      (RPC_WSTR)RCM_RPC_PROTSEQ,
                                      NULL,
                                      (RPC_WSTR)RCM_RPC_ENDPOINT,
                                      NULL,
                                      &StringBinding);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcBindingFromStringBindingW(StringBinding, Binding);
    RpcStringFreeW(&StringBinding);
    return Status;
}

/* TermService is not running or the session has no connection behind it */
static
BOOLEAN
RcmIsUnreachable(
    _In_ HRESULT Result)
{
    return Result == HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED) ||
           Result == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
           Result == HRESULT_FROM_WIN32(RPC_S_UNKNOWN_IF);
}

static
HRESULT
RcmGetListenerArray(
    _In_opt_ HANDLE hServer,
    _Out_ PLISTENERENUM *Listeners,
    _Out_ PULONG Count)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Result;
    DWORD Error;

    *Listeners = NULL;
    *Count = 0;

    Error = RcmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    RpcTryExcept
    {
        Result = RpcGetAllListeners(Binding, Listeners, 1, Count);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    RpcBindingFree(&Binding);

    if (FAILED(Result))
    {
        MIDL_user_free(*Listeners);
        *Listeners = NULL;
        *Count = 0;
    }

    return Result;
}

static
VOID
RcmFillEntry(
    _In_ const LISTENERENUM *Source,
    _Out_ PSESSIONIDW Entry)
{
    const LISTENERENUM_LEVEL1 *Item = &Source->Data.ListenerEnum_Level1;

    Entry->SessionId = (ULONG)Item->Id;
    Entry->State = Item->State ? State_Listen : State_Down;
    lstrcpynW(Entry->WinStationName, Item->Name, ARRAYSIZE(Entry->WinStationName));
}

HRESULT
RcmQueryClientData(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ReturnLength)
{
    RPC_BINDING_HANDLE Binding;
    BYTE *Data = NULL;
    ULONG DataLength = 0;
    HRESULT Result;
    DWORD Error;

    Error = RcmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    RpcTryExcept
    {
        Result = RpcGetClientData(Binding, SessionId, &Data, &DataLength);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    RpcBindingFree(&Binding);

    /* A session without a remote connection reads as all zero */
    if (RcmIsUnreachable(Result))
    {
        RtlZeroMemory(Buffer, Length);
        *ReturnLength = Length;
        Result = S_OK;
    }
    else if (SUCCEEDED(Result) && Data)
    {
        RtlCopyMemory(Buffer, Data, min(Length, DataLength));
        *ReturnLength = DataLength;
    }

    if (Data)
    {
        SecureZeroMemory(Data, DataLength);
        MIDL_user_free(Data);
    }

    return Result;
}

HRESULT
RcmQueryRemoteAddress(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ReturnLength)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Result;
    DWORD Error;

    C_ASSERT(sizeof(RCM_REMOTEADDRESS) == sizeof(WINSTATIONREMOTEADDRESS));

    Error = RcmBind(hServer, &Binding);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    if (Length != sizeof(WINSTATIONREMOTEADDRESS))
    {
        RpcBindingFree(&Binding);
        return E_INVALIDARG;
    }

    RpcTryExcept
    {
        Result = RpcGetRemoteAddress(Binding, SessionId, (PRCM_REMOTEADDRESS)Buffer);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;

    RpcBindingFree(&Binding);

    if (SUCCEEDED(Result))
        *ReturnLength = sizeof(WINSTATIONREMOTEADDRESS);

    return Result;
}

/* The array comes from LocalAlloc */
HRESULT
RcmEnumerateListeners(
    _In_opt_ HANDLE hServer,
    _Outptr_result_buffer_maybenull_(*Count) PSESSIONIDW *Listeners,
    _Out_ PULONG Count)
{
    PLISTENERENUM Array;
    PSESSIONIDW Entries;
    ULONG Total, Index;
    HRESULT Result;

    *Listeners = NULL;
    *Count = 0;

    Result = RcmGetListenerArray(hServer, &Array, &Total);
    if (FAILED(Result) || Total == 0)
    {
        MIDL_user_free(Array);
        return Result;
    }

    Entries = LocalAlloc(LMEM_ZEROINIT, Total * sizeof(*Entries));
    if (!Entries)
    {
        MIDL_user_free(Array);
        return E_OUTOFMEMORY;
    }

    for (Index = 0; Index < Total; Index++)
        RcmFillEntry(&Array[Index], &Entries[Index]);

    MIDL_user_free(Array);

    *Listeners = Entries;
    *Count = Total;
    return S_OK;
}

HRESULT
RcmFindListener(
    _In_opt_ HANDLE hServer,
    _In_ ULONG ListenerId,
    _Out_ PSESSIONIDW Listener)
{
    PLISTENERENUM Array;
    ULONG Total, Index;
    HRESULT Result;

    RtlZeroMemory(Listener, sizeof(*Listener));

    Result = RcmGetListenerArray(hServer, &Array, &Total);
    if (FAILED(Result))
        return Result;

    Result = HRESULT_FROM_WIN32(ERROR_CTX_WINSTATION_NOT_FOUND);
    for (Index = 0; Index < Total; Index++)
    {
        if ((ULONG)Array[Index].Data.ListenerEnum_Level1.Id == ListenerId)
        {
            RcmFillEntry(&Array[Index], Listener);
            Result = S_OK;
            break;
        }
    }

    MIDL_user_free(Array);
    return Result;
}
