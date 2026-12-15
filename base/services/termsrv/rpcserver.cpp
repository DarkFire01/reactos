/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TermSrvApi: RCMPublic, RCMListener and the session manager events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

#define TS_RPC_MAX_CALLS        1234
#define TS_LISTENER_TAG         'nLsT'

/* What an HLISTENER stands for */
typedef struct _TS_LISTENER_CONTEXT
{
    ULONG Tag;
    CTsListener *Listener;
} TS_LISTENER_CONTEXT, *PTS_LISTENER_CONTEXT;

/* Every local caller may reach the endpoint, the interfaces check further */
static const WCHAR TsEndpointSddl[] = L"D:(A;;GRGWGX;;;WD)(A;;GA;;;SY)(A;;GA;;;BA)";

/* FUNCTIONS ****************************************************************/

extern "C"
void __RPC_FAR * __RPC_USER
MIDL_user_allocate(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

extern "C"
void __RPC_USER
MIDL_user_free(
    _In_opt_ void __RPC_FAR *Pointer)
{
    if (Pointer)
        HeapFree(GetProcessHeap(), 0, Pointer);
}

typedef enum _TS_CALLER_KIND
{
    TsCallerUser,
    TsCallerService,
    TsCallerAdmin,
    TsCallerSystem
} TS_CALLER_KIND;

/* Who the caller of the current call is, and in which session it runs */
static
TS_CALLER_KIND
TsQueryCaller(
    _Out_opt_ PULONG CallerSession)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    TS_CALLER_KIND Kind = TsCallerUser;
    PSID Administrators = NULL;
    BOOL Member = FALSE;
    HANDLE Token;
    DWORD Length;

    if (CallerSession)
        *CallerSession = (ULONG)-1;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return TsCallerUser;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
    {
        RpcRevertToSelf();
        return TsCallerUser;
    }

    if (CallerSession)
        GetTokenInformation(Token, TokenSessionId, CallerSession, sizeof(*CallerSession), &Length);

    if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length))
    {
        if (IsWellKnownSid(User->User.Sid, WinLocalSystemSid))
            Kind = TsCallerSystem;
        else if (IsWellKnownSid(User->User.Sid, WinLocalServiceSid) ||
                 IsWellKnownSid(User->User.Sid, WinNetworkServiceSid))
            Kind = TsCallerService;
    }

    if (Kind == TsCallerUser &&
        AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &Administrators))
    {
        if (CheckTokenMembership(Token, Administrators, &Member) && Member)
            Kind = TsCallerAdmin;
        FreeSid(Administrators);
    }

    CloseHandle(Token);
    RpcRevertToSelf();
    return Kind;
}

/* Users may ask about their own session, services and administrators about any */
static
BOOL
TsCallerMayQuery(
    _In_ ULONG SessionId)
{
    ULONG CallerSession;

    if (TsQueryCaller(&CallerSession) != TsCallerUser)
        return TRUE;

    return CallerSession == SessionId;
}

static
RPC_STATUS
CALLBACK
TsPublicSecurityCallback(
    _In_ RPC_IF_HANDLE Interface,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Interface);
    UNREFERENCED_PARAMETER(Context);

    return RPC_S_OK;
}

static
VOID
TsCopyName(
    _Out_writes_(Count) PWSTR Target,
    _In_ SIZE_T Count,
    _In_ PCWSTR Source)
{
    StringCchCopyNW(Target, Count, Source, Count - 1);
}

/* WINSTATIONCLIENTW from what the protocol reported about the client */
static
VOID
TsBuildClientData(
    _In_ CTsConnection *Connection,
    _Out_ PWINSTATIONCLIENTW Client)
{
    PWRDS_CLIENT_DATA Data = &Connection->ClientData;

    ZeroMemory(Client, sizeof(*Client));
    Client->ProtocolType = PROTOCOL_RDP;

    if (!Connection->HaveClientData)
        return;

    Client->fDisableCtrlAltDel = Data->fDisableCtrlAltDel;
    Client->fMouse = Data->fMouse;
    Client->fDoubleClickDetect = Data->fDoubleClickDetect;
    Client->fPromptForPassword = Data->fPromptForPassword;
    Client->fMaximizeShell = Data->fMaximizeShell;
    Client->fEnableWindowsKey = Data->fEnableWindowsKey;
    Client->fRemoteConsoleAudio = Data->fRemoteConsoleAudio;
    Client->fPasswordIsScPin = Data->fPasswordIsScPin;
    Client->fNoAudioPlayback = Data->fNoAudioPlayback;
    Client->fUsingSavedCreds = Data->fUsingSavedCreds;

    /* The password stays with the connection */
    TsCopyName(Client->ClientName, ARRAYSIZE(Client->ClientName), Data->ClientName);
    TsCopyName(Client->Domain, ARRAYSIZE(Client->Domain), Data->Domain);
    TsCopyName(Client->UserName, ARRAYSIZE(Client->UserName), Data->UserName);
    TsCopyName(Client->WorkDirectory, ARRAYSIZE(Client->WorkDirectory), Data->WorkDirectory);
    TsCopyName(Client->InitialProgram, ARRAYSIZE(Client->InitialProgram), Data->InitialProgram);
    TsCopyName(Client->ClientAddress, ARRAYSIZE(Client->ClientAddress), Data->ClientAddress);
    TsCopyName(Client->ImeFileName, ARRAYSIZE(Client->ImeFileName), Data->imeFileName);
    TsCopyName(Client->ClientDirectory, ARRAYSIZE(Client->ClientDirectory), Data->ClientDirectory);
    TsCopyName(Client->AudioDriverName, ARRAYSIZE(Client->AudioDriverName), Data->AudioDriverName);
    TsCopyName(Client->ClientDigProductId, ARRAYSIZE(Client->ClientDigProductId), Data->ClientDigProductId);

    Client->SerialNumber = Data->SerialNumber;
    Client->EncryptionLevel = Data->EncryptionLevel;
    Client->ClientAddressFamily = Data->ClientAddressFamily;
    Client->HRes = Data->HRes;
    Client->VRes = Data->VRes;
    Client->ColorDepth = Data->ColorDepth;
    Client->KeyboardLayout = Data->KeyboardLayout;
    Client->KeyboardType = Data->KeyboardType;
    Client->KeyboardSubType = Data->KeyboardSubType;
    Client->KeyboardFunctionKey = Data->KeyboardFunctionKey;
    Client->ClientBuildNumber = Data->ClientBuildNumber;
    Client->ClientProductId = Data->ClientProductId;
    Client->OutBufCountHost = Data->OutBufCountHost;
    Client->OutBufCountClient = Data->OutBufCountClient;
    Client->OutBufLength = Data->OutBufLength;
    Client->ClientSessionId = Data->ClientSessionId;
    Client->PerformanceFlags = Data->PerformanceFlags;
    Client->ActiveInputLocale = Data->ActiveInputLocale;
    C_ASSERT(sizeof(Client->ClientTimeZone) == sizeof(Data->ClientTimeZone));
    CopyMemory(&Client->ClientTimeZone, &Data->ClientTimeZone, sizeof(Client->ClientTimeZone));
}

/* RCMPublic ****************************************************************/

HRESULT
RpcGetClientData(
    handle_t hBinding,
    ULONG SessionId,
    BYTE **ppBuff,
    ULONG *pOutBuffByteLen)
{
    CTsConnection *Connection;
    PWINSTATIONCLIENTW Client;

    UNREFERENCED_PARAMETER(hBinding);

    *ppBuff = NULL;
    *pOutBuffByteLen = 0;

    if (!TsCallerMayQuery(SessionId))
        return E_ACCESSDENIED;

    Client = (PWINSTATIONCLIENTW)MIDL_user_allocate(sizeof(*Client));
    if (!Client)
        return E_OUTOFMEMORY;

    /* A session without a remote terminal has no client to tell about */
    Connection = TsRcmFindConnection(SessionId);
    if (Connection)
    {
        TsBuildClientData(Connection, Client);
        Connection->Release();
    }

    *ppBuff = (BYTE *)Client;
    *pOutBuffByteLen = sizeof(*Client);
    return S_OK;
}

HRESULT
RpcGetConfigData(
    handle_t hBinding,
    ULONG SessionId,
    BYTE **ppBuff,
    ULONG *pOutBuffByteLen)
{
    UNREFERENCED_PARAMETER(hBinding);
    UNREFERENCED_PARAMETER(SessionId);

    *ppBuff = NULL;
    *pOutBuffByteLen = 0;
    return E_NOTIMPL;
}

HRESULT
RpcGetProtocolStatus(
    handle_t hBinding,
    ULONG SessionId,
    RCM_PROTOCOLSTATUS_INFO_TYPE InfoType,
    BYTE **ppProtoStatus,
    ULONG *pcbProtoStatus)
{
    WRDS_PROTOCOL_STATUS Status;
    CTsConnection *Connection;
    PPROTOCOLSTATUS Out;
    HRESULT Result;

    UNREFERENCED_PARAMETER(hBinding);

    *ppProtoStatus = NULL;
    *pcbProtoStatus = 0;

    if (InfoType != RcmProtocolStatusBasic)
        return E_INVALIDARG;

    if (!TsCallerMayQuery(SessionId))
        return E_ACCESSDENIED;

    Connection = TsRcmFindConnection(SessionId);
    if (!Connection)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    Result = Connection->GetProtocolStatus(&Status);
    Connection->Release();
    if (FAILED(Result))
        return Result;

    Out = (PPROTOCOLSTATUS)MIDL_user_allocate(sizeof(*Out));
    if (!Out)
        return E_OUTOFMEMORY;

    /* The counters line up until ProtocolType and Length */
    CopyMemory(&Out->Output, &Status.Output, FIELD_OFFSET(PROTOCOLCOUNTERS, Specific));
    CopyMemory(&Out->Input, &Status.Input, FIELD_OFFSET(PROTOCOLCOUNTERS, Specific));
    Out->Cache.ProtocolType = Status.Cache.ProtocolType;
    Out->Cache.Length = Status.Cache.Length;
    Out->AsyncSignal = Status.AsyncSignal;
    Out->AsyncSignalMask = Status.AsyncSignalMask;

    *ppProtoStatus = (BYTE *)Out;
    *pcbProtoStatus = sizeof(*Out);
    return S_OK;
}

HRESULT
RpcGetLastInputTime(
    handle_t hBinding,
    ULONG SessionId,
    hyper *pLastInputTime)
{
    CTsConnection *Connection;
    ULONG64 Time = 0;
    HRESULT Result;

    UNREFERENCED_PARAMETER(hBinding);

    *pLastInputTime = 0;

    if (!TsCallerMayQuery(SessionId))
        return E_ACCESSDENIED;

    Connection = TsRcmFindConnection(SessionId);
    if (!Connection)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    Result = Connection->GetLastInputTime(&Time);
    Connection->Release();

    *pLastInputTime = (hyper)Time;
    return Result;
}

HRESULT
RpcGetRemoteAddress(
    handle_t hBinding,
    ULONG SessionId,
    PRCM_REMOTEADDRESS pRemoteAddress)
{
    CTsConnection *Connection;
    PWRDS_SOCKADDR Address;
    HRESULT Result = S_OK;

    UNREFERENCED_PARAMETER(hBinding);

    ZeroMemory(pRemoteAddress, sizeof(*pRemoteAddress));

    if (!TsCallerMayQuery(SessionId))
        return E_ACCESSDENIED;

    Connection = TsRcmFindConnection(SessionId);
    if (!Connection)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    Address = &Connection->ClientData.ClientSockAddress;
    if (!Connection->HaveClientData)
    {
        Result = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    else if (Address->sin_family == AF_INET)
    {
        pRemoteAddress->sin_family = AF_INET;
        pRemoteAddress->u.ipv4.sin_port = Address->u.ipv4.sin_port;
        pRemoteAddress->u.ipv4.in_addr = Address->u.ipv4.in_addr;
    }
    else if (Address->sin_family == AF_INET6)
    {
        pRemoteAddress->sin_family = AF_INET6;
        pRemoteAddress->u.ipv6.sin6_port = Address->u.ipv6.sin6_port;
        pRemoteAddress->u.ipv6.sin6_flowinfo = Address->u.ipv6.sin6_flowinfo;
        CopyMemory(pRemoteAddress->u.ipv6.sin6_addr,
                   Address->u.ipv6.sin6_addr,
                   sizeof(pRemoteAddress->u.ipv6.sin6_addr));
        pRemoteAddress->u.ipv6.sin6_scope_id = Address->u.ipv6.sin6_scope_id;
    }
    else
    {
        Result = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }

    Connection->Release();
    return Result;
}

HRESULT
RpcShadow(
    handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return E_NOTIMPL;
}

HRESULT
RpcShadowTarget(
    handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return E_NOTIMPL;
}

HRESULT
RpcShadowStop(
    handle_t hBinding)
{
    UNREFERENCED_PARAMETER(hBinding);
    return E_NOTIMPL;
}

HRESULT
RpcGetAllListeners(
    handle_t hBinding,
    PLISTENERENUM *ppListeners,
    DWORD Level,
    ULONG *pNumListeners)
{
    UNREFERENCED_PARAMETER(hBinding);

    *ppListeners = NULL;
    *pNumListeners = 0;

    if (Level != 1)
        return E_INVALIDARG;

    return TsRcmCopyListeners(ppListeners, pNumListeners);
}

HRESULT
RpcGetSessionProtocolLastInputTime(
    handle_t hBinding,
    ULONG SessionId,
    RCM_PROTOCOLSTATUS_INFO_TYPE InfoType,
    BYTE **ppProtoStatus,
    ULONG *pcbProtoStatus,
    hyper *pLastInputTime)
{
    HRESULT Result;

    *pLastInputTime = 0;

    Result = RpcGetProtocolStatus(hBinding, SessionId, InfoType, ppProtoStatus, pcbProtoStatus);
    if (FAILED(Result))
        return Result;

    return RpcGetLastInputTime(hBinding, SessionId, pLastInputTime);
}

HRESULT
RpcGetUserCertificates(
    handle_t hBinding,
    ULONG SessionId,
    ULONG *pcCerts,
    BYTE **ppbCerts,
    ULONG *pcbCerts)
{
    UNREFERENCED_PARAMETER(hBinding);
    UNREFERENCED_PARAMETER(SessionId);

    *pcCerts = 0;
    *ppbCerts = NULL;
    *pcbCerts = 0;
    return E_NOTIMPL;
}

HRESULT
RpcQuerySessionData(
    handle_t hBinding,
    ULONG SessionId,
    RCM_QUERY_SESSION_DATA_TYPE type,
    BYTE *pbInputData,
    DWORD cbInputData,
    BYTE *pbSessionData,
    ULONG cbSessionData,
    ULONG *pcbReturnLength,
    ULONG *pcbRequireBufferSize)
{
    UNREFERENCED_PARAMETER(hBinding);
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(pbInputData);
    UNREFERENCED_PARAMETER(cbInputData);
    UNREFERENCED_PARAMETER(pbSessionData);
    UNREFERENCED_PARAMETER(cbSessionData);

    *pcbReturnLength = 0;
    *pcbRequireBufferSize = 0;
    return E_NOTIMPL;
}

/* RCMListener **************************************************************/

static
PTS_LISTENER_CONTEXT
TsListenerFromHandle(
    _In_ HLISTENER Handle)
{
    PTS_LISTENER_CONTEXT Context = (PTS_LISTENER_CONTEXT)Handle;

    if (!Context || Context->Tag != TS_LISTENER_TAG)
        return NULL;

    return Context;
}

HRESULT
RpcOpenListener(
    handle_t hBinding,
    WCHAR *szListenerName,
    HLISTENER *phListener)
{
    PTS_LISTENER_CONTEXT Context;
    CTsListener *Listener;

    UNREFERENCED_PARAMETER(hBinding);

    *phListener = NULL;

    if (!szListenerName)
        return E_INVALIDARG;

    Listener = TsRcmFindListener(szListenerName);
    if (!Listener)
        return HRESULT_FROM_WIN32(ERROR_CTX_WINSTATION_NOT_FOUND);

    Context = (PTS_LISTENER_CONTEXT)HeapAlloc(GetProcessHeap(), 0, sizeof(*Context));
    if (!Context)
    {
        Listener->Release();
        return E_OUTOFMEMORY;
    }

    Context->Tag = TS_LISTENER_TAG;
    Context->Listener = Listener;
    *phListener = Context;
    return S_OK;
}

HRESULT
RpcCloseListener(
    HLISTENER *phListener)
{
    PTS_LISTENER_CONTEXT Context;

    Context = TsListenerFromHandle(*phListener);
    if (!Context)
        return E_HANDLE;

    Context->Tag = 0;
    Context->Listener->Release();
    HeapFree(GetProcessHeap(), 0, Context);
    *phListener = NULL;
    return S_OK;
}

HRESULT
RpcStopListener(
    HLISTENER phListener)
{
    PTS_LISTENER_CONTEXT Context;

    Context = TsListenerFromHandle(phListener);
    if (!Context)
        return E_HANDLE;

    /* Stand in for the reset right of the listener security descriptor */
    if (TsQueryCaller(NULL) < TsCallerAdmin)
        return E_ACCESSDENIED;

    return TsRcmStopListener(Context->Listener);
}

HRESULT
RpcStartListener(
    HLISTENER phListener)
{
    PTS_LISTENER_CONTEXT Context;

    Context = TsListenerFromHandle(phListener);
    if (!Context)
        return E_HANDLE;

    /* Stand in for the reset right of the listener security descriptor */
    if (TsQueryCaller(NULL) < TsCallerAdmin)
        return E_ACCESSDENIED;

    /* Configuration and policy still have the last word */
    if (!TsShouldListen(Context->Listener->Name))
        return HRESULT_FROM_WIN32(ERROR_CTX_WINSTATION_ACCESS_DENIED);

    return TsRcmStartListener(Context->Listener);
}

HRESULT
RpcIsListening(
    HLISTENER phListener,
    BOOL *pbIsListening)
{
    PTS_LISTENER_CONTEXT Context;

    *pbIsListening = FALSE;

    Context = TsListenerFromHandle(phListener);
    if (!Context)
        return E_HANDLE;

    *pbIsListening = Context->Listener->Listening;
    return S_OK;
}

void
__RPC_USER
HLISTENER_rundown(
    HLISTENER phListener)
{
    HLISTENER Handle = phListener;

    RpcCloseListener(&Handle);
}

/* Registration *************************************************************/

typedef struct _TS_INTERFACE
{
    RPC_IF_HANDLE *Spec;
    RPC_IF_CALLBACK_FN *Callback;
} TS_INTERFACE;

static const TS_INTERFACE TsInterfaces[] =
{
    {&RCMPublic_v1_0_s_ifspec, TsPublicSecurityCallback},
    {&RCMListener_v1_0_s_ifspec, TsPublicSecurityCallback},
};

DWORD
TsRpcStart(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    RPC_STATUS Status;
    ULONG Index;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(TsEndpointSddl, SDDL_REVISION_1, &Descriptor, NULL))
        Descriptor = NULL;

    Status = RpcServerUseProtseqEpW((RPC_WSTR)RCM_RPC_PROTSEQ,
                                    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                    (RPC_WSTR)RCM_RPC_ENDPOINT,
                                    Descriptor);
    if (Descriptor)
        LocalFree(Descriptor);

    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
        return Status;

    for (Index = 0; Index < ARRAYSIZE(TsInterfaces); Index++)
    {
        Status = RpcServerRegisterIf3(*TsInterfaces[Index].Spec,
                                      NULL,
                                      NULL,
                                      RPC_IF_AUTOLISTEN,
                                      TS_RPC_MAX_CALLS,
                                      (UINT)-1,
                                      TsInterfaces[Index].Callback,
                                      NULL);
        if (Status != RPC_S_OK)
        {
            while (Index > 0)
            {
                Index -= 1;
                RpcServerUnregisterIf(*TsInterfaces[Index].Spec, NULL, FALSE);
            }
            return Status;
        }
    }

    DPRINT1("termsrv: serving ncalrpc:[%S]\n", RCM_RPC_ENDPOINT);
    return RPC_S_OK;
}

VOID
TsRpcStop(VOID)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(TsInterfaces); Index++)
        RpcServerUnregisterIf(*TsInterfaces[Index].Spec, NULL, FALSE);
}
