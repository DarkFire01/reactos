/*
 * PROJECT:     ReactOS RPC runtime
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Server call attributes, transport type and client locality queries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winternl.h"

#include "rpc.h"
#include "rpcndr.h"
#include "rpcasync.h"
#include "rpcdcep.h"

#include "wine/debug.h"

#include "rpc_binding.h"
#include "rpc_server.h"
#include "rpc_notify.h"

WINE_DEFAULT_DEBUG_CHANNEL(rpc);

static const ULONG RpcpCallAttributesSize[] =
{
    0,
    sizeof(RPC_CALL_ATTRIBUTES_V1_W),
    sizeof(RPC_CALL_ATTRIBUTES_V2_W),
    sizeof(RPC_CALL_ATTRIBUTES_V3_W)
};

/* A binding the runtime handed to a server routine for one call */
static
BOOL
RpcpIsServerCall(
    _In_ RpcBinding *Binding)
{
    return Binding->server &&
           Binding->FromConn &&
           Binding->FromConn->server_binding == Binding;
}

static
BOOL
RpcpIsLrpcConnection(
    _In_ const RpcConnection *Connection)
{
    return !strcmp(rpcrt4_conn_get_name(Connection), "ncalrpc");
}

/**
 * @brief Resolves the call a query is about.
 *
 * A NULL handle means the call dispatched on this thread.
 */
static
RPC_STATUS
RpcpResolveServerCall(
    _In_opt_ RPC_BINDING_HANDLE Handle,
    _Out_ RpcBinding **Binding)
{
    if (!Handle)
    {
        *Binding = RPCRT4_GetThreadCurrentCallHandle();
        return *Binding ? RPC_S_OK : RPC_S_NO_CALL_ACTIVE;
    }

    *Binding = (RpcBinding *)Handle;
    return RpcpIsServerCall(*Binding) ? RPC_S_OK : RPC_S_INVALID_BINDING;
}

static
unsigned int
RpcpTransportFromProtseq(
    _In_ const char *Protseq)
{
    if (!strcmp(Protseq, "ncalrpc"))
        return TRANSPORT_TYPE_LPC;
    if (!strncmp(Protseq, "ncadg_", 6))
        return TRANSPORT_TYPE_DG;
    return TRANSPORT_TYPE_CN;
}

/**
 * @brief Copies a NUL terminated string into a call attributes buffer.
 *
 * The length is in bytes and always receives the full size of the string.
 */
static
RPC_STATUS
RpcpCopyNameOut(
    _In_ PCWSTR Name,
    _Inout_ ULONG *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) unsigned short *Buffer)
{
    ULONG Needed = (ULONG)(wcslen(Name) + 1) * sizeof(WCHAR);
    RPC_STATUS Status = RPC_S_OK;

    if (*BufferLength < Needed)
        Status = ERROR_MORE_DATA;
    else
        memcpy(Buffer, Name, Needed);

    *BufferLength = Needed;
    return Status;
}

/**
 * @brief Reads the user SID of the client of a local call.
 *
 * The pipe transport keeps no copy of the client SID, so the client is
 * impersonated just long enough to read it and the old thread token is put back.
 */
static
RPC_STATUS
RpcpQueryClientSid(
    _In_ RpcConnection *Connection,
    _Out_writes_bytes_(SidSize) PSID Sid,
    _In_ ULONG SidSize)
{
    union
    {
        TOKEN_USER User;
        UCHAR Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } Info;
    HANDLE SavedToken = NULL;
    HANDLE ClientToken = NULL;
    DWORD Length;
    RPC_STATUS Status;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_IMPERSONATE, TRUE, &SavedToken))
        SavedToken = NULL;

    SetThreadToken(NULL, NULL);
    Status = rpcrt4_conn_impersonate_client(Connection);
    if (Status == RPC_S_OK && !OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &ClientToken))
        Status = RPC_S_NO_CONTEXT_AVAILABLE;
    SetThreadToken(NULL, SavedToken);
    if (SavedToken)
        CloseHandle(SavedToken);
    if (Status != RPC_S_OK)
        return Status;

    if (!GetTokenInformation(ClientToken, TokenUser, &Info, sizeof(Info), &Length) ||
        !CopySid(SidSize, Sid, Info.User.User.Sid))
    {
        Status = ERROR_NONE_MAPPED;
    }

    CloseHandle(ClientToken);
    return Status;
}

/**
 * @brief Builds DOMAIN\user for a SID through the local LSA only.
 */
static
RPC_STATUS
RpcpLookupClientSid(
    _In_ PSID Sid,
    _Outptr_ PWSTR *UserName)
{
    DWORD NameCapacity = 256;
    DWORD DomainCapacity = 128;
    DWORD NameCount;
    DWORD DomainCount;
    PWSTR Name;
    PWSTR Domain;
    SID_NAME_USE Use;

    *UserName = NULL;

    for (;;)
    {
        Name = malloc(NameCapacity * sizeof(WCHAR));
        Domain = malloc((DomainCapacity + 1 + NameCapacity) * sizeof(WCHAR));
        if (!Name || !Domain)
        {
            free(Name);
            free(Domain);
            return RPC_S_OUT_OF_MEMORY;
        }

        NameCount = NameCapacity;
        DomainCount = DomainCapacity;
        if (LookupAccountSidLocalW(Sid, Name, &NameCount, Domain, &DomainCount, &Use))
            break;

        free(Name);
        free(Domain);

        /* Retry only when LSA asked for more room */
        if (NameCount <= NameCapacity && DomainCount <= DomainCapacity)
            return ERROR_NONE_MAPPED;

        NameCapacity = max(NameCapacity, NameCount);
        DomainCapacity = max(DomainCapacity, DomainCount);
    }

    wcscat(Domain, L"\\");
    wcscat(Domain, Name);
    free(Name);

    *UserName = Domain;
    return RPC_S_OK;
}

static
RPC_STATUS
RpcpQueryClientUserName(
    _In_ RpcConnection *Connection,
    _Outptr_ PWSTR *UserName)
{
    ULONG Sid[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    RPC_STATUS Status;

    *UserName = NULL;

    Status = RpcpQueryClientSid(Connection, (PSID)Sid, sizeof(Sid));
    if (Status != RPC_S_OK)
        return Status;

    return RpcpLookupClientSid((PSID)Sid, UserName);
}

/* SNEGO reports the package it settled on, not itself */
static
RPC_STATUS
RpcpQueryNegotiatedService(
    _In_ RpcConnection *Connection,
    _Out_ ULONG *AuthnSvc)
{
    SecPkgContext_NegotiationInfoW Info;
    SECURITY_STATUS SecStatus;
    RPC_STATUS Status;

    ZeroMemory(&Info, sizeof(Info));
    SecStatus = QueryContextAttributesW(&Connection->ctx, SECPKG_ATTR_NEGOTIATION_INFO, &Info);
    if (SecStatus != SEC_E_OK)
        return RPC_S_OUT_OF_MEMORY;

    if (Info.NegotiationState != SECPKG_NEGOTIATION_COMPLETE || !Info.PackageInfo)
    {
        Status = RPC_S_SEC_PKG_ERROR;
    }
    else
    {
        *AuthnSvc = Info.PackageInfo->wRPCID;
        Status = RPC_S_OK;
    }

    if (Info.PackageInfo)
        FreeContextBuffer(Info.PackageInfo);
    return Status;
}

static
RPC_STATUS
RpcpInquireLrpcCall(
    _In_ RpcBinding *Binding,
    _Inout_ RPC_CALL_ATTRIBUTES_V3_W *Attributes)
{
    RpcConnection *Connection = Binding->FromConn;
    ULONG Flags = Attributes->Flags;
    ULONG ClientPid = 0;
    ULONG CallStatus;
    USHORT OpNum;
    PWSTR UserName;
    RPC_STATUS Status = RPC_S_OK;

    RpcpCallNotifyQuery(Binding, &OpNum, &CallStatus);

    Attributes->AuthenticationLevel = RPC_C_AUTHN_LEVEL_PKT_PRIVACY;
    Attributes->AuthenticationService = RPC_C_AUTHN_WINNT;
    Attributes->NullSession = FALSE;
    Attributes->ProtocolSequence = RPC_PROTSEQ_LRPC;

    if (Flags & RPC_QUERY_IS_CLIENT_LOCAL)
        Attributes->IsClientLocal = rcclLocal;

    if (Flags & RPC_QUERY_CLIENT_PID)
    {
        if (Connection->ops->inquire_client_pid)
            Connection->ops->inquire_client_pid(Connection, &ClientPid);
        Attributes->ClientPID = ULongToHandle(ClientPid);
    }

    Attributes->CallStatus = CallStatus;
    Attributes->CallType = rctNormal;

    if (Flags & RPC_QUERY_CALL_LOCAL_ADDRESS)
        return RPC_S_CANNOT_SUPPORT;

    Attributes->OpNum = OpNum;
    Attributes->InterfaceUuid = Connection->ActiveInterface.SyntaxGUID;

    if (Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
    {
        Status = RpcpQueryClientUserName(Connection, &UserName);
        if (Status != RPC_S_OK)
            return Status;

        Status = RpcpCopyNameOut(UserName,
                                 &Attributes->ClientPrincipalNameBufferLength,
                                 Attributes->ClientPrincipalName);
        free(UserName);
    }

    /* Local calls have no server principal */
    if (Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME)
        Attributes->ServerPrincipalNameBufferLength = 0;

    Attributes->KernelModeCaller = FALSE;
    return Status;
}

static
RPC_STATUS
RpcpInquireConnectionCall(
    _In_ RpcBinding *Binding,
    _Inout_ RPC_CALL_ATTRIBUTES_V3_W *Attributes)
{
    RpcConnection *Connection = Binding->FromConn;
    const char *Protseq = rpcrt4_conn_get_name(Connection);
    RPC_CALL_LOCAL_ADDRESS_V1 *LocalAddress;
    RPCP_CLIENT_ID ClientId;
    ULONG Flags = Attributes->Flags;
    ULONG AddressFormat;
    ULONG CallStatus;
    USHORT OpNum;
    BOOL IsLocal;
    WCHAR *Principal;
    RPC_STATUS Status;

    RpcpCallNotifyQuery(Binding, &OpNum, &CallStatus);

    Attributes->OpNum = OpNum;
    Attributes->InterfaceUuid = Connection->ActiveInterface.SyntaxGUID;

    /* Only local RPC knows the client process */
    if (Flags & RPC_QUERY_CLIENT_PID)
        return RPC_S_CANNOT_SUPPORT;

    if (Connection->AuthInfo && SecIsValidHandle(&Connection->ctx))
    {
        Attributes->AuthenticationLevel = Connection->AuthInfo->AuthnLevel;
        if (Connection->AuthInfo->AuthnSvc == RPC_C_AUTHN_GSS_NEGOTIATE)
        {
            Status = RpcpQueryNegotiatedService(Connection, &Attributes->AuthenticationService);
            if (Status != RPC_S_OK)
                return Status;
        }
        else
        {
            Attributes->AuthenticationService = Connection->AuthInfo->AuthnSvc;
        }
        Attributes->NullSession = (Connection->attr & ASC_RET_NULL_SESSION) != 0;
    }
    else
    {
        if (!(Flags & RPC_QUERY_NO_AUTH_REQUIRED))
            return RPC_S_BINDING_HAS_NO_AUTH;

        Attributes->AuthenticationLevel = RPC_C_AUTHN_LEVEL_NONE;
        Attributes->AuthenticationService = RPC_C_AUTHN_NONE;
        Attributes->NullSession = FALSE;
    }

    Attributes->KernelModeCaller = FALSE;

    if (!strcmp(Protseq, "ncacn_np"))
        Attributes->ProtocolSequence = RPC_PROTSEQ_NMP;
    else if (!strcmp(Protseq, "ncacn_http"))
        Attributes->ProtocolSequence = RPC_PROTSEQ_HTTP;
    else
        Attributes->ProtocolSequence = RPC_PROTSEQ_TCP;

    if (Flags & RPC_QUERY_CLIENT_ID)
    {
        if (RpcpConnQueryClientId(Connection, &ClientId) == RPC_S_OK)
        {
            BOOL TooSmall = Attributes->ClientIdentifierBufferLength < ClientId.Size;

            Attributes->ClientIdentifierBufferLength = ClientId.Size;
            if (TooSmall)
                return ERROR_MORE_DATA;
            memcpy(Attributes->ClientIdentifier, ClientId.Data, ClientId.Size);
        }
        else
        {
            Attributes->ClientIdentifierBufferLength = 0;
        }
    }

    if (Flags & RPC_QUERY_IS_CLIENT_LOCAL)
    {
        if (Attributes->ProtocolSequence == RPC_PROTSEQ_NMP)
        {
            Status = RpcpConnIsClientLocal(Connection, &IsLocal);
            if (Status != RPC_S_OK)
                return Status;
            Attributes->IsClientLocal = IsLocal ? rcclLocal : rcclRemote;
        }
        else
        {
            Attributes->IsClientLocal = rcclClientUnknownLocality;
        }
    }

    Attributes->CallStatus = CallStatus;
    Attributes->CallType = rctNormal;

    if (Flags & RPC_QUERY_CALL_LOCAL_ADDRESS)
    {
        LocalAddress = Attributes->CallLocalAddress;
        if (!LocalAddress)
            return ERROR_INVALID_PARAMETER;
        if (LocalAddress->Version != 1)
            return RPC_S_CANNOT_SUPPORT;

        Status = RpcpConnQueryLocalAddress(Connection,
                                           LocalAddress->Buffer,
                                           &LocalAddress->BufferSize,
                                           &AddressFormat);
        if (Status != RPC_S_OK)
            return Status;
        LocalAddress->AddressFormat = AddressFormat;
    }

    /* Connection oriented calls never report the client principal here */
    if (Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
        Attributes->ClientPrincipalNameBufferLength = 0;

    if (!(Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME))
        return RPC_S_OK;

    Principal = NULL;
    if (Connection->AuthInfo && SecIsValidHandle(&Connection->ctx))
    {
        Status = RpcpServerGetRegisteredPrincipal(Connection->AuthInfo->AuthnSvc, &Principal);
        if (Status != RPC_S_OK)
            return Status;
    }

    if (!Principal)
    {
        Attributes->ServerPrincipalNameBufferLength = 0;
        return RPC_S_OK;
    }

    Status = RpcpCopyNameOut(Principal,
                             &Attributes->ServerPrincipalNameBufferLength,
                             Attributes->ServerPrincipalName);
    free(Principal);
    return Status;
}

/***********************************************************************
 *             I_RpcBindingInqTransportType (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
I_RpcBindingInqTransportType(
    _In_opt_ RPC_BINDING_HANDLE Binding,
    _Out_ unsigned int *Type)
{
    RpcBinding *Handle = (RpcBinding *)Binding;
    const char *Protseq;

    TRACE("(%p, %p)\n", Binding, Type);

    if (!Handle)
    {
        Handle = RPCRT4_GetThreadCurrentCallHandle();
        if (!Handle)
            return RPC_S_NO_CALL_ACTIVE;
    }

    if (RpcpIsServerCall(Handle))
        Protseq = rpcrt4_conn_get_name(Handle->FromConn);
    else
        Protseq = Handle->Protseq;

    if (!Protseq)
        return RPC_S_INVALID_BINDING;

    *Type = RpcpTransportFromProtseq(Protseq);
    return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcServerInqTransportType (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
I_RpcServerInqTransportType(
    _Out_ unsigned int *Type)
{
    RpcBinding *Binding = RPCRT4_GetThreadCurrentCallHandle();

    if (!Binding)
        return RPC_S_NO_CALL_ACTIVE;

    *Type = RpcpTransportFromProtseq(rpcrt4_conn_get_name(Binding->FromConn));
    return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcBindingIsClientLocal (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
I_RpcBindingIsClientLocal(
    _In_opt_ RPC_BINDING_HANDLE BindingHandle,
    _Out_ unsigned int *ClientLocalFlag)
{
    RpcBinding *Binding;
    RPC_STATUS Status;
    BOOL IsLocal;

    TRACE("(%p, %p)\n", BindingHandle, ClientLocalFlag);

    Status = RpcpResolveServerCall(BindingHandle, &Binding);
    if (Status != RPC_S_OK)
        return Status;

    if (RpcpIsLrpcConnection(Binding->FromConn))
    {
        *ClientLocalFlag = TRUE;
        return RPC_S_OK;
    }

    Status = RpcpConnIsClientLocal(Binding->FromConn, &IsLocal);
    if (Status == RPC_S_OK)
        *ClientLocalFlag = IsLocal;
    return Status;
}

/***********************************************************************
 *             I_RpcBindingInqLocalClientPID (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
I_RpcBindingInqLocalClientPID(
    _In_opt_ RPC_BINDING_HANDLE Binding,
    _Out_ ULONG *ClientPID)
{
    RpcBinding *CallBinding;
    RpcConnection *Connection;
    RPC_STATUS Status;

    TRACE("(%p, %p)\n", Binding, ClientPID);

    Status = RpcpResolveServerCall(Binding, &CallBinding);
    if (Status != RPC_S_OK)
        return Status;

    Connection = CallBinding->FromConn;
    if (!RpcpIsLrpcConnection(Connection) || !Connection->ops->inquire_client_pid)
        return RPC_S_INVALID_BINDING;

    return Connection->ops->inquire_client_pid(Connection, ClientPID);
}

/***********************************************************************
 *             RpcServerInqBindingHandle (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
RpcServerInqBindingHandle(
    _Out_ RPC_BINDING_HANDLE *Binding)
{
    RpcBinding *CallBinding = RPCRT4_GetThreadCurrentCallHandle();

    if (!CallBinding)
        return RPC_S_NO_CALL_ACTIVE;

    *Binding = CallBinding;
    return RPC_S_OK;
}

/***********************************************************************
 *             RpcBindingServerFromClient (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
RpcBindingServerFromClient(
    _In_opt_ RPC_BINDING_HANDLE ClientBinding,
    _Out_ RPC_BINDING_HANDLE *ServerBinding)
{
    RpcBinding *Binding = (RpcBinding *)ClientBinding;
    RpcConnection *Connection;
    char ComputerName[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD NameLength = ARRAY_SIZE(ComputerName);
    RPC_CSTR StringBinding = NULL;
    char *Address = NULL;
    RPC_STATUS NilStatus;
    RPC_STATUS Status;

    TRACE("(%p, %p)\n", ClientBinding, ServerBinding);

    if (!Binding)
    {
        Binding = RPCRT4_GetThreadCurrentCallHandle();
        if (!Binding)
        {
            *ServerBinding = NULL;
            return RPC_S_NO_CALL_ACTIVE;
        }
    }
    else if (!RpcpIsServerCall(Binding))
    {
        *ServerBinding = NULL;
        return RPC_S_WRONG_KIND_OF_BINDING;
    }

    Connection = Binding->FromConn;
    if (RpcpIsLrpcConnection(Connection))
    {
        if (!GetComputerNameA(ComputerName, &NameLength))
            return RPC_S_OUT_OF_RESOURCES;

        Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncalrpc", (RPC_CSTR)ComputerName,
                                          NULL, NULL, &StringBinding);
        if (Status != RPC_S_OK)
            return Status;

        Status = RpcBindingFromStringBindingA(StringBinding, ServerBinding);
        RpcStringFreeA(&StringBinding);
        return Status;
    }

    Status = RpcpConnQueryClientAddress(Connection, &Address);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)rpcrt4_conn_get_name(Connection),
                                      (RPC_CSTR)Address, NULL, NULL, &StringBinding);
    free(Address);
    if (Status != RPC_S_OK)
        return Status;

    Status = RpcBindingFromStringBindingA(StringBinding, ServerBinding);
    RpcStringFreeA(&StringBinding);

    if (Status == RPC_S_OK && !UuidIsNil(&Binding->ObjectUuid, &NilStatus))
        Status = RpcBindingSetObject(*ServerBinding, &Binding->ObjectUuid);

    return Status;
}

/***********************************************************************
 *             RpcServerInqCallAttributesW (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
RpcServerInqCallAttributesW(
    _In_opt_ RPC_BINDING_HANDLE ClientBinding,
    _Inout_ void *RpcCallAttributes)
{
    RPC_CALL_ATTRIBUTES_V3_W *Caller = RpcCallAttributes;
    RPC_CALL_ATTRIBUTES_V3_W Copy;
    RPC_CALL_ATTRIBUTES_V3_W *Attributes;
    RpcBinding *Binding;
    unsigned int Version = Caller->Version;
    ULONG Flags = Caller->Flags;
    RPC_STATUS Status;

    TRACE("(%p, %p)\n", ClientBinding, RpcCallAttributes);

    if (Version < 1 || Version > 3)
        return ERROR_INVALID_PARAMETER;

    if ((Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME) &&
        !Caller->ServerPrincipalName && Caller->ServerPrincipalNameBufferLength)
    {
        return ERROR_INVALID_PARAMETER;
    }

    if ((Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME) &&
        !Caller->ClientPrincipalName && Caller->ClientPrincipalNameBufferLength)
    {
        return ERROR_INVALID_PARAMETER;
    }

    if (Version == 3 && (Flags & RPC_QUERY_CLIENT_ID) &&
        !Caller->ClientIdentifier && Caller->ClientIdentifierBufferLength)
    {
        return ERROR_INVALID_PARAMETER;
    }

    Status = RpcpResolveServerCall(ClientBinding, &Binding);
    if (Status != RPC_S_OK)
        return Status;

    /* Older layouts are a prefix of the newest one */
    if (Version == 3)
    {
        Attributes = Caller;
    }
    else
    {
        ZeroMemory(&Copy, sizeof(Copy));
        memcpy(&Copy, Caller, RpcpCallAttributesSize[Version]);
        Copy.Version = 3;
        Attributes = &Copy;
    }

    if (RpcpIsLrpcConnection(Binding->FromConn))
        Status = RpcpInquireLrpcCall(Binding, Attributes);
    else
        Status = RpcpInquireConnectionCall(Binding, Attributes);

    if ((Status == RPC_S_OK || Status == ERROR_MORE_DATA) && Version != 3)
    {
        memcpy(Caller, &Copy, RpcpCallAttributesSize[Version]);
        Caller->Version = Version;
    }

    return Status;
}

/***********************************************************************
 *             RpcServerInqCallAttributesA (RPCRT4.@)
 */
RPC_STATUS
RPC_ENTRY
RpcServerInqCallAttributesA(
    _In_opt_ RPC_BINDING_HANDLE ClientBinding,
    _Inout_ void *RpcCallAttributes)
{
    RPC_CALL_ATTRIBUTES_V1_A *Ansi = RpcCallAttributes;
    RPC_CALL_ATTRIBUTES_V1_W *Wide = RpcCallAttributes;
    ULONG Flags = Ansi->Flags;
    unsigned char *ServerName = NULL;
    unsigned char *ClientName = NULL;
    ULONG ServerLength = 0;
    ULONG ClientLength = 0;
    WCHAR *ServerWide = NULL;
    WCHAR *ClientWide = NULL;
    ULONG ServerBytes = 0;
    ULONG ClientBytes = 0;
    ULONG Chars;
    RPC_STATUS Status;

    TRACE("(%p, %p)\n", ClientBinding, RpcCallAttributes);

    /* Run the wide query on temporary buffers of the same character counts */
    if (Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
    {
        ClientName = Ansi->ClientPrincipalName;
        ClientLength = Ansi->ClientPrincipalNameBufferLength;
        if (ClientLength)
        {
            ClientWide = malloc((SIZE_T)ClientLength * sizeof(WCHAR));
            if (!ClientWide)
                return ERROR_OUTOFMEMORY;
        }
        else
        {
            ClientWide = (WCHAR *)ClientName;
        }
    }

    if (Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME)
    {
        ServerName = Ansi->ServerPrincipalName;
        ServerLength = Ansi->ServerPrincipalNameBufferLength;
        if (ServerLength)
        {
            ServerWide = malloc((SIZE_T)ServerLength * sizeof(WCHAR));
            if (!ServerWide)
            {
                if (ClientLength)
                    free(ClientWide);
                return ERROR_OUTOFMEMORY;
            }
        }
        else
        {
            ServerWide = (WCHAR *)ServerName;
        }

        Wide->ServerPrincipalName = ServerWide;
        Wide->ServerPrincipalNameBufferLength = ServerLength * sizeof(WCHAR);
    }

    if (Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
    {
        Wide->ClientPrincipalName = ClientWide;
        Wide->ClientPrincipalNameBufferLength = ClientLength * sizeof(WCHAR);
    }

    Status = RpcServerInqCallAttributesW(ClientBinding, RpcCallAttributes);

    /* Put the caller's buffers back */
    if (Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
    {
        ClientBytes = Wide->ClientPrincipalNameBufferLength;
        Ansi->ClientPrincipalName = ClientName;
        Ansi->ClientPrincipalNameBufferLength = ClientLength;
    }

    if (Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME)
    {
        ServerBytes = Wide->ServerPrincipalNameBufferLength;
        Ansi->ServerPrincipalName = ServerName;
        Ansi->ServerPrincipalNameBufferLength = ServerLength;
    }

    if (Status == RPC_S_OK || Status == ERROR_MORE_DATA)
    {
        if (Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME)
        {
            Chars = ServerBytes / sizeof(WCHAR);
            Ansi->ServerPrincipalNameBufferLength = Chars;
            if (Chars && Chars <= ServerLength)
                RtlUnicodeToMultiByteN((PCHAR)ServerName, Chars, NULL, ServerWide, ServerBytes);
        }

        if (Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
        {
            Chars = ClientBytes / sizeof(WCHAR);
            Ansi->ClientPrincipalNameBufferLength = Chars;
            if (Chars && Chars <= ClientLength)
                RtlUnicodeToMultiByteN((PCHAR)ClientName, Chars, NULL, ClientWide, ClientBytes);
        }
    }

    if (ClientLength)
        free(ClientWide);
    if (ServerLength)
        free(ServerWide);

    return Status;
}
