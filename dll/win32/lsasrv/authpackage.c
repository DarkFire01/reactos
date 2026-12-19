/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/win32/lsasrv/authpackage.c
 * PURPOSE:     Authentication package management routines
 * COPYRIGHT:   Copyright 2013 Eric Kohl
 */

#include "lsasrv.h"

#include <ndk/sefuncs.h>
#include <ndk/umfuncs.h>

typedef PVOID PLSA_CLIENT_REQUEST;

typedef NTSTATUS (NTAPI *PLSA_CREATE_LOGON_SESSION)(PLUID);
typedef NTSTATUS (NTAPI *PLSA_DELETE_LOGON_SESSION)(PLUID);
typedef NTSTATUS (NTAPI *PLSA_ADD_CREDENTIAL)(PLUID, ULONG, PLSA_STRING, PLSA_STRING);
typedef NTSTATUS (NTAPI *PLSA_GET_CREDENTIALS)(PLUID, ULONG, PULONG, BOOLEAN, PLSA_STRING, PULONG, PLSA_STRING);
typedef NTSTATUS (NTAPI *PLSA_DELETE_CREDENTIAL)(PLUID, ULONG, PLSA_STRING);
typedef PVOID (NTAPI *PLSA_ALLOCATE_LSA_HEAP)(ULONG);
typedef VOID (NTAPI *PLSA_FREE_LSA_HEAP)(PVOID);
typedef NTSTATUS (NTAPI *PLSA_ALLOCATE_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST, ULONG, PVOID*);
typedef NTSTATUS (NTAPI *PLSA_FREE_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST, PVOID);
typedef NTSTATUS (NTAPI *PLSA_COPY_TO_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST, ULONG,
 PVOID, PVOID);
typedef NTSTATUS (NTAPI *PLSA_COPY_FROM_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST,
 ULONG, PVOID, PVOID);
typedef NTSTATUS (NTAPI *PLSA_GET_CLIENT_INFO)(PLSAP_CLIENT_INFO);
typedef BOOLEAN (NTAPI *PLSA_GET_CALL_INFO)(PLSAP_CALL_INFO);

typedef struct LSA_DISPATCH_TABLE
{
    PLSA_CREATE_LOGON_SESSION CreateLogonSession;
    PLSA_DELETE_LOGON_SESSION DeleteLogonSession;
    PLSA_ADD_CREDENTIAL AddCredential;
    PLSA_GET_CREDENTIALS GetCredentials;
    PLSA_DELETE_CREDENTIAL DeleteCredential;
    PLSA_ALLOCATE_LSA_HEAP AllocateLsaHeap;
    PLSA_FREE_LSA_HEAP FreeLsaHeap;
    PLSA_ALLOCATE_CLIENT_BUFFER AllocateClientBuffer;
    PLSA_FREE_CLIENT_BUFFER FreeClientBuffer;
    PLSA_COPY_TO_CLIENT_BUFFER CopyToClientBuffer;
    PLSA_COPY_FROM_CLIENT_BUFFER CopyFromClientBuffer;

    /* Packages may treat the table as LSA_SECPKG_FUNCTION_TABLE */
    PVOID ImpersonateClient;
    PVOID UnloadPackage;
    PVOID DuplicateHandle;
    PVOID SaveSupplementalCredentials;
    PVOID CreateThread;
    PLSA_GET_CLIENT_INFO GetClientInfo;
    PVOID RegisterNotification;
    PVOID CancelNotification;
    PVOID MapBuffer;
    PVOID CreateToken;
    PVOID AuditLogon;
    PVOID CallPackage;
    PVOID FreeReturnBuffer;
    PLSA_GET_CALL_INFO GetCallInfo;
} LSA_DISPATCH_TABLE, *PLSA_DISPATCH_TABLE;


typedef NTSTATUS (NTAPI *PLSA_AP_INITIALIZE_PACKAGE)(ULONG, PLSA_DISPATCH_TABLE,
 PLSA_STRING, PLSA_STRING, PLSA_STRING *);
typedef NTSTATUS (NTAPI *PLSA_AP_CALL_PACKAGE_INTERNAL)(PLSA_CLIENT_REQUEST, PVOID, PVOID,
 ULONG, PVOID *, PULONG, PNTSTATUS);
typedef NTSTATUS (NTAPI *PLSA_AP_CALL_PACKAGE_PASSTHROUGH)(PLSA_CLIENT_REQUEST,
 PVOID, PVOID, ULONG, PVOID *, PULONG, PNTSTATUS);
typedef NTSTATUS (NTAPI *PLSA_AP_CALL_PACKAGE_UNTRUSTED)(PLSA_CLIENT_REQUEST,
 PVOID, PVOID, ULONG, PVOID *, PULONG, PNTSTATUS);
typedef VOID (NTAPI *PLSA_AP_LOGON_TERMINATED)(PLUID);
typedef NTSTATUS (NTAPI *PLSA_AP_LOGON_USER_EX2)(PLSA_CLIENT_REQUEST,
 SECURITY_LOGON_TYPE, PVOID, PVOID, ULONG, PVOID *, PULONG, PLUID, PNTSTATUS,
 PLSA_TOKEN_INFORMATION_TYPE, PVOID *, PUNICODE_STRING *, PUNICODE_STRING *,
 PUNICODE_STRING *, PVOID /*PSECPKG_PRIMARY_CRED*/, PVOID /*PSECPKG_SUPPLEMENTAL_CRED_ARRAY **/);
typedef NTSTATUS (NTAPI *PLSA_AP_LOGON_USER_EX)(PLSA_CLIENT_REQUEST,
 SECURITY_LOGON_TYPE, PVOID, PVOID, ULONG, PVOID *, PULONG, PLUID, PNTSTATUS,
 PLSA_TOKEN_INFORMATION_TYPE, PVOID *, PUNICODE_STRING *, PUNICODE_STRING *,
 PUNICODE_STRING *);

typedef NTSTATUS (NTAPI *PLSA_AP_LOGON_USER_INTERNAL)(PLSA_CLIENT_REQUEST, SECURITY_LOGON_TYPE,
 PVOID, PVOID, ULONG, PVOID *, PULONG, PLUID, PNTSTATUS, PLSA_TOKEN_INFORMATION_TYPE,
 PVOID *, PUNICODE_STRING *, PUNICODE_STRING *);

typedef struct _AUTH_PACKAGE
{
    LIST_ENTRY Entry;
    PSTRING Name;
    ULONG Id;
    PVOID ModuleHandle;

    PLSA_AP_INITIALIZE_PACKAGE LsaApInitializePackage;
    PLSA_AP_CALL_PACKAGE_INTERNAL LsaApCallPackage;
    PLSA_AP_CALL_PACKAGE_PASSTHROUGH LsaApCallPackagePassthrough;
    PLSA_AP_CALL_PACKAGE_UNTRUSTED LsaApCallPackageUntrusted;
    PLSA_AP_LOGON_TERMINATED LsaApLogonTerminated;
    PLSA_AP_LOGON_USER_EX2 LsaApLogonUserEx2;
    PLSA_AP_LOGON_USER_EX LsaApLogonUserEx;
    PLSA_AP_LOGON_USER_INTERNAL LsaApLogonUser;
} AUTH_PACKAGE, *PAUTH_PACKAGE;

VOID
NTAPI
LsaIFree_LSAPR_PRIVILEGE_SET(IN PLSAPR_PRIVILEGE_SET Ptr);

typedef wchar_t *PSAMPR_SERVER_NAME;
typedef void *SAMPR_HANDLE;

typedef struct _SAMPR_SID_INFORMATION
{
    PRPC_SID SidPointer;
} SAMPR_SID_INFORMATION, *PSAMPR_SID_INFORMATION;

typedef struct _SAMPR_PSID_ARRAY
{
    unsigned long Count;
    PSAMPR_SID_INFORMATION Sids;
} SAMPR_PSID_ARRAY, *PSAMPR_PSID_ARRAY;

NTSTATUS
NTAPI
SamIConnect(
    PSAMPR_SERVER_NAME ServerName,
    SAMPR_HANDLE *ServerHandle,
    ACCESS_MASK DesiredAccess,
    BOOLEAN Trusted);

VOID
NTAPI
SamIFree_SAMPR_ULONG_ARRAY(
    PSAMPR_ULONG_ARRAY Ptr);

NTSTATUS
__stdcall
SamrCloseHandle(
    SAMPR_HANDLE *SamHandle);

NTSTATUS
__stdcall
SamrOpenDomain(
    SAMPR_HANDLE ServerHandle,
    ACCESS_MASK DesiredAccess,
    PRPC_SID DomainId,
    SAMPR_HANDLE *DomainHandle);

NTSTATUS
__stdcall
SamrGetAliasMembership(
    SAMPR_HANDLE DomainHandle,
    PSAMPR_PSID_ARRAY SidArray,
    PSAMPR_ULONG_ARRAY Membership);


/* GLOBALS *****************************************************************/

static LIST_ENTRY PackageListHead;
static ULONG PackageId;
static LSA_DISPATCH_TABLE DispatchTable;

/* Client of the request the authentication port thread is serving */
static PLSAP_LOGON_CONTEXT CurrentCallContext;
static CLIENT_ID CurrentCallClient;
static HANDLE CurrentCallThread;

static STRING NegotiatePackageName = RTL_CONSTANT_STRING("Negotiate");
static STRING MsvPackageName = RTL_CONSTANT_STRING(MSV1_0_PACKAGE_NAME);

#define CONST_LUID(x1, x2) {x1, x2}
static const LUID SeChangeNotifyPrivilege = CONST_LUID(SE_CHANGE_NOTIFY_PRIVILEGE, 0);
static const LUID SeCreateGlobalPrivilege = CONST_LUID(SE_CREATE_GLOBAL_PRIVILEGE, 0);
static const LUID SeImpersonatePrivilege = CONST_LUID(SE_IMPERSONATE_PRIVILEGE, 0);


/* FUNCTIONS ***************************************************************/

static
NTSTATUS
NTAPI
LsapAddAuthPackage(IN PWSTR ValueName,
                   IN ULONG ValueType,
                   IN PVOID ValueData,
                   IN ULONG ValueLength,
                   IN PVOID Context,
                   IN PVOID EntryContext)
{
    PAUTH_PACKAGE Package = NULL;
    UNICODE_STRING PackageName;
    STRING ProcName;
    PULONG Id;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("LsapAddAuthPackage()\n");

    PackageName.Length = (USHORT)ValueLength - sizeof(WCHAR);
    PackageName.MaximumLength = (USHORT)ValueLength;
    PackageName.Buffer = ValueData;

    Id = (PULONG)Context;

    Package = RtlAllocateHeap(RtlGetProcessHeap(),
                                  HEAP_ZERO_MEMORY,
                                  sizeof(AUTH_PACKAGE));
    if (Package == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = LdrLoadDll(NULL,
                        NULL,
                        &PackageName,
                        &Package->ModuleHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("Loading package %wZ failed (Status 0x%08lx)\n", &PackageName, Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApInitializePackage");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApInitializePackage);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApCallPackage");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApCallPackage);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApCallPackagePassthrough");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApCallPackagePassthrough);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApCallPackageUntrusted");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApCallPackageUntrusted);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApLogonTerminated");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApLogonTerminated);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApLogonUserEx2");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApLogonUserEx2);
    if (!NT_SUCCESS(Status))
    {
        RtlInitAnsiString(&ProcName, "LsaApLogonUserEx");
        Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                        &ProcName,
                                        0,
                                        (PVOID *)&Package->LsaApLogonUserEx);
        if (!NT_SUCCESS(Status))
        {
            RtlInitAnsiString(&ProcName, "LsaApLogonUser");
            Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                            &ProcName,
                                            0,
                                            (PVOID *)&Package->LsaApLogonUser);
            if (!NT_SUCCESS(Status))
            {
                TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
                goto done;
            }
        }
    }

    /* Initialize the current package */
    Status = Package->LsaApInitializePackage(*Id,
                                             &DispatchTable,
                                             NULL,
                                             NULL,
                                             &Package->Name);
    if (!NT_SUCCESS(Status))
    {
        ERR("Package %wZ failed to initialize (Status 0x%08lx)\n", &PackageName, Status);
        goto done;
    }

    TRACE("Package Name: %s\n", Package->Name->Buffer);

    Package->Id = *Id;
    (*Id)++;

    InsertTailList(&PackageListHead, &Package->Entry);

done:
    if (!NT_SUCCESS(Status))
    {
        if (Package != NULL)
        {
            if (Package->ModuleHandle != NULL)
                LdrUnloadDll(Package->ModuleHandle);

            if (Package->Name != NULL)
            {
                if (Package->Name->Buffer != NULL)
                    RtlFreeHeap(RtlGetProcessHeap(), 0, Package->Name->Buffer);

                RtlFreeHeap(RtlGetProcessHeap(), 0, Package->Name);
            }

            RtlFreeHeap(RtlGetProcessHeap(), 0, Package);
        }
    }

    return Status;
}


static
PAUTH_PACKAGE
LsapGetAuthenticationPackage(IN ULONG PackageId)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;

    ListEntry = PackageListHead.Flink;
    while (ListEntry != &PackageListHead)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);

        if (Package->Id == PackageId)
        {
            return Package;
        }

        ListEntry = ListEntry->Flink;
    }

    return NULL;
}


PVOID
NTAPI
LsapAllocateHeap(IN ULONG Length)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
}


PVOID
NTAPI
LsapAllocateHeapZero(IN ULONG Length)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
}


VOID
NTAPI
LsapFreeHeap(IN PVOID Base)
{
    RtlFreeHeap(RtlGetProcessHeap(), 0, Base);
}


static
NTSTATUS
NTAPI
LsapAllocateClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                         IN ULONG LengthRequired,
                         OUT PVOID *ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT LogonContext;
    SIZE_T Length;

    *ClientBaseAddress = NULL;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    Length = LengthRequired;
    return NtAllocateVirtualMemory(LogonContext->ClientProcessHandle,
                                   ClientBaseAddress,
                                   0,
                                   &Length,
                                   MEM_COMMIT,
                                   PAGE_READWRITE);
}


static
NTSTATUS
NTAPI
LsapFreeClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                     IN PVOID ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT LogonContext;
    SIZE_T Length;

    if (ClientBaseAddress == NULL)
        return STATUS_SUCCESS;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    Length = 0;
    return NtFreeVirtualMemory(LogonContext->ClientProcessHandle,
                               &ClientBaseAddress,
                               &Length,
                               MEM_RELEASE);
}


static
NTSTATUS
NTAPI
LsapCopyToClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                       IN ULONG Length,
                       IN PVOID ClientBaseAddress,
                       IN PVOID BufferToCopy)
{
    PLSAP_LOGON_CONTEXT LogonContext;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    return NtWriteVirtualMemory(LogonContext->ClientProcessHandle,
                                ClientBaseAddress,
                                BufferToCopy,
                                Length,
                                NULL);
}


static
NTSTATUS
NTAPI
LsapCopyFromClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                         IN ULONG Length,
                         IN PVOID BufferToCopy,
                         IN PVOID ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT LogonContext;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    return NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                               ClientBaseAddress,
                               BufferToCopy,
                               Length,
                               NULL);
}


static
VOID
LsapBeginCall(
    _In_ PLSA_API_MSG RequestMsg,
    _In_ PLSAP_LOGON_CONTEXT LogonContext)
{
    CurrentCallContext = LogonContext;
    CurrentCallClient = RequestMsg->h.ClientId;
    CurrentCallThread = NtCurrentTeb()->ClientId.UniqueThread;
}


static
VOID
LsapEndCall(VOID)
{
    CurrentCallContext = NULL;
    CurrentCallThread = NULL;
}


NTSTATUS
NTAPI
LsapGetClientInfo(
    _Out_ PLSAP_CLIENT_INFO ClientInfo)
{
    TOKEN_STATISTICS Statistics;
    PRIVILEGE_SET Required;
    HANDLE TokenHandle;
    BOOLEAN HasTcb = FALSE;
    ULONG Length;
    NTSTATUS Status;

    RtlZeroMemory(ClientInfo, sizeof(*ClientInfo));

    if (CurrentCallContext == NULL ||
        CurrentCallThread != NtCurrentTeb()->ClientId.UniqueThread)
    {
        return STATUS_INTERNAL_ERROR;
    }

    ClientInfo->ProcessID = HandleToUlong(CurrentCallClient.UniqueProcess);
    ClientInfo->ThreadID = HandleToUlong(CurrentCallClient.UniqueThread);

    Status = LsapOpenClientToken(&TokenHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenStatistics,
                                     &Statistics,
                                     sizeof(Statistics),
                                     &Length);
    if (NT_SUCCESS(Status))
    {
        ClientInfo->LogonId = Statistics.AuthenticationId;

        Required.PrivilegeCount = 1;
        Required.Control = PRIVILEGE_SET_ALL_NECESSARY;
        Required.Privilege[0].Luid.LowPart = SE_TCB_PRIVILEGE;
        Required.Privilege[0].Luid.HighPart = 0;
        Required.Privilege[0].Attributes = 0;

        if (NT_SUCCESS(NtPrivilegeCheck(TokenHandle, &Required, &HasTcb)))
            ClientInfo->HasTcbPrivilege = HasTcb;
    }

    NtClose(TokenHandle);
    return Status;
}


/**
 * @brief Opens the token the calling thread runs with.
 *
 * That is the impersonation token of the client thread when it impersonates,
 * which must allow impersonation, and the primary token of its process otherwise.
 */
NTSTATUS
LsapOpenClientToken(
    _Out_ PHANDLE TokenHandle)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_IMPERSONATION_LEVEL Level;
    HANDLE Thread;
    ULONG Length;
    NTSTATUS Status;

    *TokenHandle = NULL;

    if (CurrentCallContext == NULL ||
        CurrentCallThread != NtCurrentTeb()->ClientId.UniqueThread)
    {
        return STATUS_INTERNAL_ERROR;
    }

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtOpenThread(&Thread, THREAD_QUERY_INFORMATION, &ObjectAttributes, &CurrentCallClient);
    if (NT_SUCCESS(Status))
    {
        Status = NtOpenThreadToken(Thread, TOKEN_QUERY, TRUE, TokenHandle);
        NtClose(Thread);

        if (NT_SUCCESS(Status))
        {
            Status = NtQueryInformationToken(*TokenHandle,
                                             TokenImpersonationLevel,
                                             &Level,
                                             sizeof(Level),
                                             &Length);
            if (NT_SUCCESS(Status) && Level < SecurityImpersonation)
                Status = STATUS_BAD_IMPERSONATION_LEVEL;

            if (!NT_SUCCESS(Status))
            {
                NtClose(*TokenHandle);
                *TokenHandle = NULL;
            }

            return Status;
        }
    }

    return NtOpenProcessToken(CurrentCallContext->ClientProcessHandle,
                              TOKEN_QUERY,
                              TokenHandle);
}


static
BOOLEAN
NTAPI
LsapGetCallInfo(
    _Out_ PLSAP_CALL_INFO CallInfo)
{
    LSAP_CLIENT_INFO ClientInfo;

    RtlZeroMemory(CallInfo, sizeof(*CallInfo));

    if (!NT_SUCCESS(LsapGetClientInfo(&ClientInfo)))
        return FALSE;

    CallInfo->ProcessId = ClientInfo.ProcessID;
    CallInfo->ThreadId = ClientInfo.ThreadID;
    CallInfo->CallCount = 1;
    if (ClientInfo.HasTcbPrivilege)
        CallInfo->Attributes |= LSAP_CALL_IS_TCB;

    return TRUE;
}


static
PAUTH_PACKAGE
LsapGetMsvPackage(VOID)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;

    for (ListEntry = PackageListHead.Flink;
         ListEntry != &PackageListHead;
         ListEntry = ListEntry->Flink)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);
        if (RtlEqualString(Package->Name, &MsvPackageName, TRUE))
            return Package;
    }

    return NULL;
}


/* The built in Negotiate package hands everything but virtual and built in service accounts to MSV1_0 */
static
NTSTATUS
NTAPI
LsapNegCallPackage(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Out_ PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    PAUTH_PACKAGE Msv = LsapGetMsvPackage();

    if (Msv == NULL)
        return STATUS_NO_SUCH_PACKAGE;

    return Msv->LsaApCallPackage(ClientRequest,
                                 ProtocolSubmitBuffer,
                                 ClientBufferBase,
                                 SubmitBufferLength,
                                 ProtocolReturnBuffer,
                                 ReturnBufferLength,
                                 ProtocolStatus);
}


static
NTSTATUS
NTAPI
LsapNegCallPackageUntrusted(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Out_ PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    PAUTH_PACKAGE Msv = LsapGetMsvPackage();

    if (Msv == NULL)
        return STATUS_NO_SUCH_PACKAGE;

    return Msv->LsaApCallPackageUntrusted(ClientRequest,
                                          ProtocolSubmitBuffer,
                                          ClientBufferBase,
                                          SubmitBufferLength,
                                          ProtocolReturnBuffer,
                                          ReturnBufferLength,
                                          ProtocolStatus);
}


static
NTSTATUS
NTAPI
LsapNegCallPackagePassthrough(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Out_ PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    PAUTH_PACKAGE Msv = LsapGetMsvPackage();

    if (Msv == NULL)
        return STATUS_NO_SUCH_PACKAGE;

    return Msv->LsaApCallPackagePassthrough(ClientRequest,
                                            ProtocolSubmitBuffer,
                                            ClientBufferBase,
                                            SubmitBufferLength,
                                            ProtocolReturnBuffer,
                                            ReturnBufferLength,
                                            ProtocolStatus);
}


static
VOID
NTAPI
LsapNegLogonTerminated(
    _In_ PLUID LogonId)
{
    /* MSV1_0 is told about its own logons directly */
    UNREFERENCED_PARAMETER(LogonId);
}


static
NTSTATUS
NTAPI
LsapNegLogonUserEx2(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize,
    _Out_ PVOID *ProfileBuffer,
    _Out_ PULONG ProfileBufferSize,
    _Out_ PLUID LogonId,
    _Out_ PNTSTATUS SubStatus,
    _Out_ PLSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Out_ PVOID *TokenInformation,
    _Out_ PUNICODE_STRING *AccountName,
    _Out_ PUNICODE_STRING *AuthenticatingAuthority,
    _Out_ PUNICODE_STRING *MachineName,
    _Inout_ PVOID PrimaryCredentials,
    _Out_ PVOID SupplementalCredentials)
{
    PAUTH_PACKAGE Msv;

    if (SubmitBufferSize > sizeof(ULONG) &&
        *(PULONG)ProtocolSubmitBuffer == MsV1_0VirtualLogon &&
        (LogonType == Interactive ||
         LogonType == Batch ||
         LogonType == Service ||
         LogonType == RemoteInteractive))
    {
        *ProfileBuffer = NULL;
        *ProfileBufferSize = 0;
        *SubStatus = STATUS_SUCCESS;

        return LsapNegVirtualLogon(LogonType,
                                   ProtocolSubmitBuffer,
                                   ClientBufferBase,
                                   SubmitBufferSize,
                                   LogonId,
                                   TokenInformationType,
                                   TokenInformation,
                                   AccountName,
                                   AuthenticatingAuthority,
                                   MachineName,
                                   PrimaryCredentials);
    }

    if (LogonType == Service && SubmitBufferSize > sizeof(ULONG))
    {
        BOOLEAN Handled;
        NTSTATUS Status;

        Status = LsapNegServiceLogon(ProtocolSubmitBuffer,
                                     ClientBufferBase,
                                     SubmitBufferSize,
                                     &Handled,
                                     LogonId,
                                     TokenInformationType,
                                     TokenInformation,
                                     AccountName,
                                     AuthenticatingAuthority,
                                     MachineName,
                                     PrimaryCredentials);
        if (Handled)
        {
            *ProfileBuffer = NULL;
            *ProfileBufferSize = 0;
            *SubStatus = STATUS_SUCCESS;
            return Status;
        }
    }

    Msv = LsapGetMsvPackage();
    if (Msv == NULL || Msv->LsaApLogonUserEx2 == NULL)
        return STATUS_NO_SUCH_PACKAGE;

    return Msv->LsaApLogonUserEx2(ClientRequest,
                                  LogonType,
                                  ProtocolSubmitBuffer,
                                  ClientBufferBase,
                                  SubmitBufferSize,
                                  ProfileBuffer,
                                  ProfileBufferSize,
                                  LogonId,
                                  SubStatus,
                                  TokenInformationType,
                                  TokenInformation,
                                  AccountName,
                                  AuthenticatingAuthority,
                                  MachineName,
                                  PrimaryCredentials,
                                  SupplementalCredentials);
}


static
NTSTATUS
LsapAddNegotiatePackage(VOID)
{
    PAUTH_PACKAGE Package;

    Package = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Package));
    if (Package == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Package->Name = &NegotiatePackageName;
    Package->Id = PackageId++;
    Package->LsaApCallPackage = LsapNegCallPackage;
    Package->LsaApCallPackagePassthrough = LsapNegCallPackagePassthrough;
    Package->LsaApCallPackageUntrusted = LsapNegCallPackageUntrusted;
    Package->LsaApLogonTerminated = LsapNegLogonTerminated;
    Package->LsaApLogonUserEx2 = LsapNegLogonUserEx2;

    InsertTailList(&PackageListHead, &Package->Entry);
    return STATUS_SUCCESS;
}


NTSTATUS
LsapInitAuthPackages(VOID)
{
    RTL_QUERY_REGISTRY_TABLE AuthPackageTable[] = {
    {LsapAddAuthPackage, 0, L"Authentication Packages", NULL, REG_NONE, NULL, 0},
    {NULL, 0, NULL, NULL, REG_NONE, NULL, 0}};

    NTSTATUS Status;

    InitializeListHead(&PackageListHead);
    PackageId = 0;

    /* Initialize the dispatch table */
    DispatchTable.CreateLogonSession = &LsapCreateLogonSession;
    DispatchTable.DeleteLogonSession = &LsapDeleteLogonSession;
    DispatchTable.AddCredential = &LsapAddCredential;
    DispatchTable.GetCredentials = &LsapGetCredentials;
    DispatchTable.DeleteCredential = &LsapDeleteCredential;
    DispatchTable.AllocateLsaHeap = &LsapAllocateHeapZero;
    DispatchTable.FreeLsaHeap = &LsapFreeHeap;
    DispatchTable.AllocateClientBuffer = &LsapAllocateClientBuffer;
    DispatchTable.FreeClientBuffer = &LsapFreeClientBuffer;
    DispatchTable.CopyToClientBuffer = &LsapCopyToClientBuffer;
    DispatchTable.CopyFromClientBuffer = &LsapCopyFromClientBuffer;
    DispatchTable.GetClientInfo = &LsapGetClientInfo;
    DispatchTable.GetCallInfo = &LsapGetCallInfo;

    /* Add registered authentication packages */
    Status = RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                                    L"Lsa",
                                    AuthPackageTable,
                                    &PackageId,
                                    NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    return LsapAddNegotiatePackage();
}


NTSTATUS
LsapLookupAuthenticationPackage(PLSA_API_MSG RequestMsg,
                                PLSAP_LOGON_CONTEXT LogonContext)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;
    ULONG PackageNameLength;
    PCHAR PackageName;

    TRACE("(%p %p)\n", RequestMsg, LogonContext);

    PackageNameLength = RequestMsg->LookupAuthenticationPackage.Request.PackageNameLength;
    PackageName = RequestMsg->LookupAuthenticationPackage.Request.PackageName;

    TRACE("PackageName: %s\n", PackageName);

    ListEntry = PackageListHead.Flink;
    while (ListEntry != &PackageListHead)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);

        if ((PackageNameLength == Package->Name->Length) &&
            (_strnicmp(PackageName, Package->Name->Buffer, Package->Name->Length) == 0))
        {
            RequestMsg->LookupAuthenticationPackage.Reply.Package = Package->Id;
            return STATUS_SUCCESS;
        }

        ListEntry = ListEntry->Flink;
    }

    return STATUS_NO_SUCH_PACKAGE;
}


VOID
LsapTerminateLogon(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;

    ListEntry = PackageListHead.Flink;
    while (ListEntry != &PackageListHead)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);

        Package->LsaApLogonTerminated(LogonId);

        ListEntry = ListEntry->Flink;
    }

    LsapSspLogonTerminated(LogonId);
}


NTSTATUS
LsapCallAuthenticationPackage(PLSA_API_MSG RequestMsg,
                              PLSAP_LOGON_CONTEXT LogonContext)
{
    PAUTH_PACKAGE Package;
    PVOID LocalBuffer = NULL;
    ULONG PackageId;
    NTSTATUS Status;

    TRACE("(%p %p)\n", RequestMsg, LogonContext);

    PackageId = RequestMsg->CallAuthenticationPackage.Request.AuthenticationPackage;

    /* Get the right authentication package */
    Package = LsapGetAuthenticationPackage(PackageId);
    if (Package == NULL)
    {
        TRACE("LsapGetAuthenticationPackage() failed to find a package\n");
        return STATUS_NO_SUCH_PACKAGE;
    }

    if (RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength > 0)
    {
        LocalBuffer = RtlAllocateHeap(RtlGetProcessHeap(),
                                      HEAP_ZERO_MEMORY,
                                      RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength);
        if (LocalBuffer == NULL)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     RequestMsg->CallAuthenticationPackage.Request.ProtocolSubmitBuffer,
                                     LocalBuffer,
                                     RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
        {
            TRACE("NtReadVirtualMemory() failed (Status 0x%08lx)\n", Status);
            RtlFreeHeap(RtlGetProcessHeap(), 0, LocalBuffer);
            return Status;
        }
    }

    LsapBeginCall(RequestMsg, LogonContext);

    if (LogonContext->TrustedCaller)
        Status = Package->LsaApCallPackage((PLSA_CLIENT_REQUEST)LogonContext,
                                           LocalBuffer,
                                           RequestMsg->CallAuthenticationPackage.Request.ProtocolSubmitBuffer,
                                           RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength,
                                           &RequestMsg->CallAuthenticationPackage.Reply.ProtocolReturnBuffer,
                                           &RequestMsg->CallAuthenticationPackage.Reply.ReturnBufferLength,
                                           &RequestMsg->CallAuthenticationPackage.Reply.ProtocolStatus);
    else
        Status = Package->LsaApCallPackageUntrusted((PLSA_CLIENT_REQUEST)LogonContext,
                                                    LocalBuffer,
                                                    RequestMsg->CallAuthenticationPackage.Request.ProtocolSubmitBuffer,
                                                    RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength,
                                                    &RequestMsg->CallAuthenticationPackage.Reply.ProtocolReturnBuffer,
                                                    &RequestMsg->CallAuthenticationPackage.Reply.ReturnBufferLength,
                                                    &RequestMsg->CallAuthenticationPackage.Reply.ProtocolStatus);

    LsapEndCall();

    if (!NT_SUCCESS(Status))
    {
        TRACE("Package->LsaApCallPackage() failed (Status 0x%08lx)\n", Status);
    }

    if (LocalBuffer != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalBuffer);

    return Status;
}


static
NTSTATUS
LsapCopyLocalGroups(
    IN PLSAP_LOGON_CONTEXT LogonContext,
    IN PTOKEN_GROUPS ClientGroups,
    IN ULONG ClientGroupsCount,
    OUT PTOKEN_GROUPS *TokenGroups)
{
    ULONG LocalGroupsLength = 0;
    PTOKEN_GROUPS LocalGroups = NULL;
    ULONG SidHeaderLength = 0;
    PSID SidHeader = NULL;
    PSID SrcSid, DstSid;
    ULONG SidLength;
    ULONG AllocatedSids = 0;
    ULONG i;
    NTSTATUS Status;

    LocalGroupsLength = sizeof(TOKEN_GROUPS) +
                        (ClientGroupsCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);
    LocalGroups = RtlAllocateHeap(RtlGetProcessHeap(),
                                  HEAP_ZERO_MEMORY,
                                  LocalGroupsLength);
    if (LocalGroups == NULL)
    {
        TRACE("RtlAllocateHeap() failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                 ClientGroups,
                                 LocalGroups,
                                 LocalGroupsLength,
                                 NULL);
    if (!NT_SUCCESS(Status))
        goto done;


    SidHeaderLength  = RtlLengthRequiredSid(0);
    SidHeader = RtlAllocateHeap(RtlGetProcessHeap(),
                                HEAP_ZERO_MEMORY,
                                SidHeaderLength);
    if (SidHeader == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    for (i = 0; i < ClientGroupsCount; i++)
    {
        SrcSid = LocalGroups->Groups[i].Sid;

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     SrcSid,
                                     SidHeader,
                                     SidHeaderLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
            goto done;

        SidLength = RtlLengthSid(SidHeader);
        TRACE("Sid %lu: Length %lu\n", i, SidLength);

        DstSid = RtlAllocateHeap(RtlGetProcessHeap(),
                                 HEAP_ZERO_MEMORY,
                                 SidLength);
        if (DstSid == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     SrcSid,
                                     DstSid,
                                     SidLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, DstSid);
            goto done;
        }

        LocalGroups->Groups[i].Sid = DstSid;
        AllocatedSids++;
    }

    *TokenGroups = LocalGroups;

done:
    if (SidHeader != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, SidHeader);

    if (!NT_SUCCESS(Status))
    {
        if (LocalGroups != NULL)
        {
            for (i = 0; i < AllocatedSids; i++)
                RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups->Groups[i].Sid);

            RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups);
        }
    }

    return Status;
}


static
NTSTATUS
LsapAddLocalGroups(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    IN PTOKEN_GROUPS LocalGroups)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups;
    ULONG Length;
    ULONG i;
    ULONG j;

    if (LocalGroups == NULL || LocalGroups->GroupCount == 0)
        return STATUS_SUCCESS;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->Groups != NULL)
        {
            Length = sizeof(TOKEN_GROUPS) +
                     (LocalGroups->GroupCount + TokenInfo1->Groups->GroupCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

            Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
            if (Groups == NULL)
            {
                ERR("Group buffer allocation failed!\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Groups->GroupCount = LocalGroups->GroupCount + TokenInfo1->Groups->GroupCount;

            for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
            {
                Groups->Groups[i].Sid = TokenInfo1->Groups->Groups[i].Sid;
                Groups->Groups[i].Attributes = TokenInfo1->Groups->Groups[i].Attributes;
            }

            for (j = 0; j < LocalGroups->GroupCount; i++, j++)
            {
                Groups->Groups[i].Sid = LocalGroups->Groups[j].Sid;
                Groups->Groups[i].Attributes = LocalGroups->Groups[j].Attributes;
                LocalGroups->Groups[j].Sid = NULL;
            }

            RtlFreeHeap(RtlGetProcessHeap(), 0, TokenInfo1->Groups);

            TokenInfo1->Groups = Groups;
        }
        else
        {
            Length = sizeof(TOKEN_GROUPS) +
                     (LocalGroups->GroupCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

            Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
            if (Groups == NULL)
            {
                ERR("Group buffer allocation failed!\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Groups->GroupCount = LocalGroups->GroupCount;

            for (i = 0; i < LocalGroups->GroupCount; i++)
            {
                Groups->Groups[i].Sid = LocalGroups->Groups[i].Sid;
                Groups->Groups[i].Attributes = LocalGroups->Groups[i].Attributes;
            }

            TokenInfo1->Groups = Groups;
        }
    }
    else
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        return STATUS_NOT_IMPLEMENTED;
    }

    return STATUS_SUCCESS;
}

#define LSAP_GROUP_DEFAULT_ATTRIBUTES (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED)
#define LSAP_RESTRICTED_SERVICE_RID 99

static
BOOLEAN
LsapGroupsHaveSid(
    _In_ PTOKEN_GROUPS Groups,
    _In_ PSID Sid)
{
    ULONG i;

    for (i = 0; i < Groups->GroupCount; i++)
    {
        if (RtlEqualSid(Groups->Groups[i].Sid, Sid))
            return TRUE;
    }

    return FALSE;
}


/* Copies Sid into the next free slot, the caller sized Groups for it */
static
NTSTATUS
LsapAppendGroupSid(
    _Inout_ PTOKEN_GROUPS Groups,
    _In_ PSID Sid,
    _In_ ULONG Attributes)
{
    ULONG Length = RtlLengthSid(Sid);
    PSID Copy;

    Copy = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (Copy == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopySid(Length, Copy, Sid);
    Groups->Groups[Groups->GroupCount].Sid = Copy;
    Groups->Groups[Groups->GroupCount].Attributes = Attributes;
    Groups->GroupCount++;

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddDefaultGroups(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    IN SECURITY_LOGON_TYPE LogonType)
{
    static SID_IDENTIFIER_AUTHORITY NtAuth = {SECURITY_NT_AUTHORITY};
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups;
    PSID ExtraSids[4];
    PSID UserSid;
    SID RemoteLogonSid;
    SID AuthUsersSid;
    ULONG ExtraCount = 0;
    ULONG OldCount;
    ULONG i;
    NTSTATUS Status;

    if (TokenInformationType != LsaTokenInformationV1)
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        return STATUS_NOT_IMPLEMENTED;
    }

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;
    UserSid = TokenInfo1->User.User.Sid;

    RtlInitializeSid(&RemoteLogonSid, &NtAuth, 1);
    *RtlSubAuthoritySid(&RemoteLogonSid, 0) = SECURITY_REMOTE_LOGON_RID;
    RtlInitializeSid(&AuthUsersSid, &NtAuth, 1);
    *RtlSubAuthoritySid(&AuthUsersSid, 0) = SECURITY_AUTHENTICATED_USER_RID;

    ExtraSids[ExtraCount++] = LsapWorldSid;

    /* The logon type SIDs */
    switch (LogonType)
    {
        case Interactive:
        case CachedInteractive:
            ExtraSids[ExtraCount++] = LsapInteractiveSid;
            break;

        case Network:
        case NetworkCleartext:
            ExtraSids[ExtraCount++] = LsapNetworkSid;
            break;

        case Batch:
            ExtraSids[ExtraCount++] = LsapBatchSid;
            break;

        case Service:
            if (*RtlSubAuthorityCountSid(UserSid) != 0 &&
                *RtlSubAuthoritySid(UserSid, 0) != LSAP_RESTRICTED_SERVICE_RID)
            {
                ExtraSids[ExtraCount++] = LsapServiceSid;
            }
            break;

        case RemoteInteractive:
            ExtraSids[ExtraCount++] = &RemoteLogonSid;
            ExtraSids[ExtraCount++] = LsapInteractiveSid;
            break;

        default:
            break;
    }

    /* Everybody except the guest account is an authenticated user */
    if (*RtlSubAuthorityCountSid(UserSid) != 0 &&
        LsapGetRelativeIdFromSid(UserSid) != DOMAIN_USER_RID_GUEST)
    {
        ExtraSids[ExtraCount++] = &AuthUsersSid;
    }

    OldCount = TokenInfo1->Groups ? TokenInfo1->Groups->GroupCount : 0;
    Groups = RtlAllocateHeap(RtlGetProcessHeap(),
                             HEAP_ZERO_MEMORY,
                             sizeof(TOKEN_GROUPS) +
                             (OldCount + ExtraCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES));
    if (Groups == NULL)
    {
        ERR("Group buffer allocation failed!\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (OldCount != 0)
    {
        RtlCopyMemory(Groups->Groups,
                      TokenInfo1->Groups->Groups,
                      OldCount * sizeof(SID_AND_ATTRIBUTES));
    }
    Groups->GroupCount = OldCount;

    if (TokenInfo1->Groups != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenInfo1->Groups);
    TokenInfo1->Groups = Groups;

    for (i = 0; i < ExtraCount; i++)
    {
        if (LsapGroupsHaveSid(Groups, ExtraSids[i]))
            continue;

        Status = LsapAppendGroupSid(Groups, ExtraSids[i], LSAP_GROUP_DEFAULT_ATTRIBUTES);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}


/*
 * Without caller supplied groups a logon gets a fresh logon SID,
 * and batch and service logons the LOCAL SID too.
 */
static
NTSTATUS
LsapBuildDefaultLocalGroups(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _Outptr_ PTOKEN_GROUPS *LocalGroups)
{
    static SID_IDENTIFIER_AUTHORITY NtAuth = {SECURITY_NT_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY LocalAuth = {SECURITY_LOCAL_SID_AUTHORITY};
    PTOKEN_GROUPS Groups;
    PSID Sid;
    LUID LogonLuid;
    NTSTATUS Status;

    *LocalGroups = NULL;

    Groups = RtlAllocateHeap(RtlGetProcessHeap(),
                             HEAP_ZERO_MEMORY,
                             sizeof(TOKEN_GROUPS) + sizeof(SID_AND_ATTRIBUTES));
    if (Groups == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (LogonType == Batch || LogonType == Service)
    {
        Status = RtlAllocateAndInitializeSid(&LocalAuth, 1, SECURITY_LOCAL_RID,
                                             0, 0, 0, 0, 0, 0, 0, &Sid);
        if (!NT_SUCCESS(Status))
            goto Fail;

        Groups->Groups[Groups->GroupCount].Sid = Sid;
        Groups->Groups[Groups->GroupCount].Attributes = LSAP_GROUP_DEFAULT_ATTRIBUTES;
        Groups->GroupCount++;
    }

    Status = NtAllocateLocallyUniqueId(&LogonLuid);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = RtlAllocateAndInitializeSid(&NtAuth, SECURITY_LOGON_IDS_RID_COUNT,
                                         SECURITY_LOGON_IDS_RID,
                                         (ULONG)LogonLuid.HighPart,
                                         LogonLuid.LowPart,
                                         0, 0, 0, 0, 0, &Sid);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Groups->Groups[Groups->GroupCount].Sid = Sid;
    Groups->Groups[Groups->GroupCount].Attributes = LSAP_GROUP_DEFAULT_ATTRIBUTES | SE_GROUP_LOGON_ID;
    Groups->GroupCount++;

    *LocalGroups = Groups;
    return STATUS_SUCCESS;

Fail:
    while (Groups->GroupCount != 0)
    {
        Groups->GroupCount--;
        RtlFreeSid(Groups->Groups[Groups->GroupCount].Sid);
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
    return Status;
}


static
NTSTATUS
LsapAppendSidToGroups(
    IN PTOKEN_GROUPS *TokenGroups,
    IN PSID DomainSid,
    IN ULONG RelativeId)
{
    PTOKEN_GROUPS Groups;
    PSID Sid;
    ULONG Length;
    ULONG i;

    Sid = LsapAppendRidToSid(DomainSid, RelativeId);
    if (Sid == NULL)
    {
        ERR("Group SID creation failed!\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (*TokenGroups == NULL)
    {
        Length = sizeof(TOKEN_GROUPS) +
                 (1 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

        Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (Groups == NULL)
        {
            ERR("Group buffer allocation failed!\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Groups->GroupCount = 1;

        Groups->Groups[0].Sid = Sid;
        Groups->Groups[0].Attributes =
            SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

        *TokenGroups = Groups;
    }
    else
    {
        for (i = 0; i < (*TokenGroups)->GroupCount; i++)
        {
            if (RtlEqualSid((*TokenGroups)->Groups[i].Sid, Sid))
            {
                RtlFreeHeap(RtlGetProcessHeap(), 0, Sid);
                return STATUS_SUCCESS;
            }
        }

        Length = sizeof(TOKEN_GROUPS) +
                 ((*TokenGroups)->GroupCount + 1 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

        Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (Groups == NULL)
        {
            ERR("Group buffer allocation failed!\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Groups->GroupCount = (*TokenGroups)->GroupCount;

        for (i = 0; i < (*TokenGroups)->GroupCount; i++)
        {
            Groups->Groups[i].Sid = (*TokenGroups)->Groups[i].Sid;
            Groups->Groups[i].Attributes = (*TokenGroups)->Groups[i].Attributes;
        }

        Groups->Groups[Groups->GroupCount].Sid = Sid;
        Groups->Groups[Groups->GroupCount].Attributes =
            SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

        Groups->GroupCount++;

        RtlFreeHeap(RtlGetProcessHeap(), 0, *TokenGroups);

        *TokenGroups = Groups;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddSamGroups(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    SAMPR_HANDLE ServerHandle = NULL;
    SAMPR_HANDLE BuiltinDomainHandle = NULL;
    SAMPR_HANDLE AccountDomainHandle = NULL;
    SAMPR_PSID_ARRAY SidArray;
    SAMPR_ULONG_ARRAY BuiltinMembership;
    SAMPR_ULONG_ARRAY AccountMembership;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    if (TokenInformationType != LsaTokenInformationV1)
        return STATUS_SUCCESS;

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

    SidArray.Count = TokenInfo1->Groups->GroupCount + 1;
    SidArray.Sids = RtlAllocateHeap(RtlGetProcessHeap(),
                                    HEAP_ZERO_MEMORY,
                                    (TokenInfo1->Groups->GroupCount + 1) * sizeof(PRPC_SID));
    if (SidArray.Sids == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    SidArray.Sids[0].SidPointer = TokenInfo1->User.User.Sid;
    for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
        SidArray.Sids[i + 1].SidPointer = TokenInfo1->Groups->Groups[i].Sid;

    BuiltinMembership.Element = NULL;
    AccountMembership.Element = NULL;

    Status = SamIConnect(NULL,
                         &ServerHandle,
                         SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN,
                         FALSE);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamIConnect failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrOpenDomain(ServerHandle,
                            DOMAIN_GET_ALIAS_MEMBERSHIP,
                            BuiltinDomainSid,
                            &BuiltinDomainHandle);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrOpenDomain failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrOpenDomain(ServerHandle,
                            DOMAIN_GET_ALIAS_MEMBERSHIP,
                            AccountDomainSid,
                            &AccountDomainHandle);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrOpenDomain failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrGetAliasMembership(BuiltinDomainHandle,
                                    &SidArray,
                                    &BuiltinMembership);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrGetAliasMembership failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrGetAliasMembership(AccountDomainHandle,
                                    &SidArray,
                                    &AccountMembership);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrGetAliasMembership failed (Status %08lx)\n", Status);
        goto done;
    }

    TRACE("Builtin Memberships: %lu\n", BuiltinMembership.Count);
    for (i = 0; i < BuiltinMembership.Count; i++)
    {
        TRACE("RID %lu: %lu (0x%lx)\n", i, BuiltinMembership.Element[i], BuiltinMembership.Element[i]);
        Status = LsapAppendSidToGroups(&TokenInfo1->Groups,
                                       BuiltinDomainSid,
                                       BuiltinMembership.Element[i]);
        if (!NT_SUCCESS(Status))
        {
            TRACE("LsapAppendSidToGroups failed (Status %08lx)\n", Status);
            goto done;
        }
    }

    TRACE("Account Memberships: %lu\n", AccountMembership.Count);
    for (i = 0; i < AccountMembership.Count; i++)
    {
        TRACE("RID %lu: %lu (0x%lx)\n", i, AccountMembership.Element[i], AccountMembership.Element[i]);
        Status = LsapAppendSidToGroups(&TokenInfo1->Groups,
                                       AccountDomainSid,
                                       AccountMembership.Element[i]);
        if (!NT_SUCCESS(Status))
        {
            TRACE("LsapAppendSidToGroups failed (Status %08lx)\n", Status);
            goto done;
        }
    }

done:
    RtlFreeHeap(RtlGetProcessHeap(), 0, SidArray.Sids);

    if (AccountMembership.Element != NULL)
        SamIFree_SAMPR_ULONG_ARRAY(&AccountMembership);

    if (BuiltinMembership.Element != NULL)
        SamIFree_SAMPR_ULONG_ARRAY(&BuiltinMembership);

    if (AccountDomainHandle != NULL)
        SamrCloseHandle(&AccountDomainHandle);

    if (BuiltinDomainHandle != NULL)
        SamrCloseHandle(&BuiltinDomainHandle);

    if (ServerHandle != NULL)
        SamrCloseHandle(&ServerHandle);

//    return Status;

    return STATUS_SUCCESS;
}


/**
 * @brief Returns the account domain aliases that hold Sid, marked as resource groups.
 *
 * Groups is NULL when there are none. SAM being unreachable is not an error.
 */
NTSTATUS
LsapQueryResourceGroups(
    _In_ PSID Sid,
    _Outptr_result_maybenull_ PTOKEN_GROUPS *Groups)
{
    SAMPR_HANDLE ServerHandle = NULL;
    SAMPR_HANDLE DomainHandle = NULL;
    SAMPR_SID_INFORMATION SidInfo;
    SAMPR_PSID_ARRAY SidArray;
    SAMPR_ULONG_ARRAY Membership = {0, NULL};
    PTOKEN_GROUPS List = NULL;
    PSID GroupSid;
    ULONG i;
    NTSTATUS Status;

    *Groups = NULL;

    SidInfo.SidPointer = Sid;
    SidArray.Count = 1;
    SidArray.Sids = &SidInfo;

    Status = SamIConnect(NULL, &ServerHandle, SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN, FALSE);
    if (NT_SUCCESS(Status))
        Status = SamrOpenDomain(ServerHandle, DOMAIN_GET_ALIAS_MEMBERSHIP, AccountDomainSid, &DomainHandle);
    if (NT_SUCCESS(Status))
        Status = SamrGetAliasMembership(DomainHandle, &SidArray, &Membership);
    if (!NT_SUCCESS(Status))
    {
        WARN("Resource groups unavailable (Status 0x%08lx)\n", Status);
        Status = STATUS_SUCCESS;
        goto done;
    }

    if (Membership.Count == 0)
        goto done;

    List = RtlAllocateHeap(RtlGetProcessHeap(),
                           HEAP_ZERO_MEMORY,
                           FIELD_OFFSET(TOKEN_GROUPS, Groups[Membership.Count]));
    if (List == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    for (i = 0; i < Membership.Count; i++)
    {
        GroupSid = LsapAppendRidToSid(AccountDomainSid, Membership.Element[i]);
        if (GroupSid == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }

        List->Groups[List->GroupCount].Sid = GroupSid;
        List->Groups[List->GroupCount].Attributes = SE_GROUP_RESOURCE | SE_GROUP_MANDATORY |
                                                    SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED;
        List->GroupCount++;
    }

    *Groups = List;
    List = NULL;

done:
    if (List != NULL)
    {
        for (i = 0; i < List->GroupCount; i++)
            RtlFreeHeap(RtlGetProcessHeap(), 0, List->Groups[i].Sid);
        RtlFreeHeap(RtlGetProcessHeap(), 0, List);
    }

    if (Membership.Element != NULL)
        SamIFree_SAMPR_ULONG_ARRAY(&Membership);

    if (DomainHandle != NULL)
        SamrCloseHandle(&DomainHandle);

    if (ServerHandle != NULL)
        SamrCloseHandle(&ServerHandle);

    return Status;
}


/*
 * Gives the token its integrity level: system for the service accounts, high for
 * administrators and holders of elevated privileges, medium for users. The
 * label goes last in the groups. LimitedRid receives the level of the filtered
 * half of a split token, or LSAP_NO_INTEGRITY_LABEL when the package set one.
 */
static
NTSTATUS
LsapAddIntegrityGroup(
    _In_ PVOID TokenInformation,
    _In_ LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Out_ PULONG FullRid,
    _Out_ PULONG LimitedRid)
{
    static SID_IDENTIFIER_AUTHORITY LabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups;
    PSID LabelSid = NULL;
    ULONG Rid;
    ULONG i, Length;
    NTSTATUS Status;

    *FullRid = LSAP_NO_INTEGRITY_LABEL;
    *LimitedRid = LSAP_NO_INTEGRITY_LABEL;

    if (TokenInformationType != LsaTokenInformationV1)
        return STATUS_SUCCESS;

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

    /* The authentication package already chose one */
    if (!LsapChooseIntegrityRid(TokenInfo1, FALSE, &Rid))
        return STATUS_SUCCESS;

    LsapChooseIntegrityRid(TokenInfo1, TRUE, LimitedRid);

    Status = RtlAllocateAndInitializeSid(&LabelAuthority, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &LabelSid);
    if (!NT_SUCCESS(Status))
        return Status;

    i = TokenInfo1->Groups ? TokenInfo1->Groups->GroupCount : 0;
    Length = sizeof(TOKEN_GROUPS) + (i + 1 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);
    Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
    if (Groups == NULL)
    {
        RtlFreeSid(LabelSid);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (i)
        RtlCopyMemory(Groups->Groups, TokenInfo1->Groups->Groups, i * sizeof(SID_AND_ATTRIBUTES));
    Groups->Groups[i].Sid = LabelSid;
    Groups->Groups[i].Attributes = SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED;
    Groups->GroupCount = i + 1;

    if (TokenInfo1->Groups)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenInfo1->Groups);
    TokenInfo1->Groups = Groups;

    *FullRid = Rid;
    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapSetTokenOwner(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PSID_AND_ATTRIBUTES OwnerSid = NULL;
    ULONG i, Length;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->Owner.Owner != NULL)
            return STATUS_SUCCESS;

        OwnerSid = &TokenInfo1->User.User;
        for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
        {
            if (EqualSid(TokenInfo1->Groups->Groups[i].Sid, LsapAdministratorsSid))
            {
                OwnerSid = &TokenInfo1->Groups->Groups[i];
                break;
            }
        }

        Length = RtlLengthSid(OwnerSid->Sid);
        TokenInfo1->Owner.Owner = DispatchTable.AllocateLsaHeap(Length);
        if (TokenInfo1->Owner.Owner == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(TokenInfo1->Owner.Owner,
                      OwnerSid->Sid,
                      Length);
        OwnerSid->Attributes |= SE_GROUP_OWNER;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddTokenDefaultDacl(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PACL Dacl = NULL;
    ULONG Length;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->DefaultDacl.DefaultDacl != NULL)
            return STATUS_SUCCESS;

        Length = sizeof(ACL) +
                 (2 * sizeof(ACCESS_ALLOWED_ACE)) +
                 RtlLengthSid(TokenInfo1->Owner.Owner) +
                 RtlLengthSid(LsapLocalSystemSid);

        Dacl = DispatchTable.AllocateLsaHeap(Length);
        if (Dacl == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCreateAcl(Dacl, Length, ACL_REVISION);

        RtlAddAccessAllowedAce(Dacl,
                               ACL_REVISION,
                               GENERIC_ALL,
                               TokenInfo1->Owner.Owner);

        /* SID: S-1-5-18 */
        RtlAddAccessAllowedAce(Dacl,
                               ACL_REVISION,
                               GENERIC_ALL,
                               LsapLocalSystemSid);

        TokenInfo1->DefaultDacl.DefaultDacl = Dacl;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddPrivilegeToTokenPrivileges(PTOKEN_PRIVILEGES *TokenPrivileges,
                                  PLSAPR_LUID_AND_ATTRIBUTES Privilege)
{
    PTOKEN_PRIVILEGES LocalPrivileges;
    ULONG Length, TokenPrivilegeCount, i;
    NTSTATUS Status = STATUS_SUCCESS;

    if (*TokenPrivileges == NULL)
    {
        Length = sizeof(TOKEN_PRIVILEGES) +
                 (1 - ANYSIZE_ARRAY) * sizeof(LUID_AND_ATTRIBUTES);
        LocalPrivileges = RtlAllocateHeap(RtlGetProcessHeap(),
                                          0,
                                          Length);
        if (LocalPrivileges == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        LocalPrivileges->PrivilegeCount = 1;
        LocalPrivileges->Privileges[0].Luid = Privilege->Luid;
        LocalPrivileges->Privileges[0].Attributes = Privilege->Attributes;
    }
    else
    {
        TokenPrivilegeCount = (*TokenPrivileges)->PrivilegeCount;

        for (i = 0; i < TokenPrivilegeCount; i++)
        {
            if (RtlEqualLuid(&(*TokenPrivileges)->Privileges[i].Luid, &Privilege->Luid))
                return STATUS_SUCCESS;
        }

        Length = sizeof(TOKEN_PRIVILEGES) +
                 (TokenPrivilegeCount + 1 - ANYSIZE_ARRAY) * sizeof(LUID_AND_ATTRIBUTES);
        LocalPrivileges = RtlAllocateHeap(RtlGetProcessHeap(),
                                          0,
                                          Length);
        if (LocalPrivileges == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        LocalPrivileges->PrivilegeCount = TokenPrivilegeCount + 1;
        for (i = 0; i < TokenPrivilegeCount; i++)
        {
            LocalPrivileges->Privileges[i].Luid = (*TokenPrivileges)->Privileges[i].Luid;
            LocalPrivileges->Privileges[i].Attributes = (*TokenPrivileges)->Privileges[i].Attributes;
        }

        LocalPrivileges->Privileges[TokenPrivilegeCount].Luid = Privilege->Luid;
        LocalPrivileges->Privileges[TokenPrivilegeCount].Attributes = Privilege->Attributes;

        RtlFreeHeap(RtlGetProcessHeap(), 0, *TokenPrivileges);
    }

    *TokenPrivileges = LocalPrivileges;

    return Status;
}

/* Also returns the logon rights the user and its groups hold together */
static
NTSTATUS
LsapSetPrivileges(
    _In_ PVOID TokenInformation,
    _In_ LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Out_ PULONG SystemAccess)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    LSAPR_HANDLE PolicyHandle = NULL;
    LSAPR_HANDLE AccountHandle = NULL;
    PLSAPR_PRIVILEGE_SET Privileges = NULL;
    ACCESS_MASK Access;
    PSID Sid;
    ULONG i, j;
    NTSTATUS Status;

    *SystemAccess = 0;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        Status = LsarOpenPolicy(NULL,
                                NULL,
                                0,
                                &PolicyHandle);
        if (!NT_SUCCESS(Status))
            return Status;

        /* Index 0 is the user, the groups follow */
        for (i = 0; i <= TokenInfo1->Groups->GroupCount; i++)
        {
            Sid = (i == 0) ? TokenInfo1->User.User.Sid : TokenInfo1->Groups->Groups[i - 1].Sid;

            Status = LsarOpenAccount(PolicyHandle,
                                     Sid,
                                     ACCOUNT_VIEW,
                                     &AccountHandle);
            if (!NT_SUCCESS(Status))
                continue;

            if (NT_SUCCESS(LsarGetSystemAccessAccount(AccountHandle, &Access)))
                *SystemAccess |= Access;

            Status = LsarEnumeratePrivilegesAccount(AccountHandle,
                                                    &Privileges);
            if (NT_SUCCESS(Status))
            {
                for (j = 0; j < Privileges->PrivilegeCount; j++)
                {
                    Status = LsapAddPrivilegeToTokenPrivileges(&TokenInfo1->Privileges,
                                                               &(Privileges->Privilege[j]));
                    if (!NT_SUCCESS(Status))
                    {
                        /* We failed, clean everything and return */
                        LsaIFree_LSAPR_PRIVILEGE_SET(Privileges);
                        LsarClose(&AccountHandle);
                        LsarClose(&PolicyHandle);

                        return Status;
                    }
                }

                LsaIFree_LSAPR_PRIVILEGE_SET(Privileges);
                Privileges = NULL;
            }

            LsarClose(&AccountHandle);
        }

        LsarClose(&PolicyHandle);

        if (TokenInfo1->Privileges != NULL)
        {
            for (i = 0; i < TokenInfo1->Privileges->PrivilegeCount; i++)
            {
                if (RtlEqualLuid(&TokenInfo1->Privileges->Privileges[i].Luid, &SeChangeNotifyPrivilege) ||
                    RtlEqualLuid(&TokenInfo1->Privileges->Privileges[i].Luid, &SeCreateGlobalPrivilege) ||
                    RtlEqualLuid(&TokenInfo1->Privileges->Privileges[i].Luid, &SeImpersonatePrivilege))
                {
                    TokenInfo1->Privileges->Privileges[i].Attributes |= SE_PRIVILEGE_ENABLED | SE_PRIVILEGE_ENABLED_BY_DEFAULT;
                }
            }
        }
    }

    return STATUS_SUCCESS;
}


/* NT AUTHORITY\<Rid> with a single sub authority */
static
BOOLEAN
LsapIsNtAuthoritySid(
    _In_ PSID Sid,
    _In_ ULONG Rid)
{
    static const SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

    return *RtlSubAuthorityCountSid(Sid) == 1 &&
           RtlEqualMemory(RtlIdentifierAuthoritySid(Sid), &NtAuthority, sizeof(NtAuthority)) &&
           *RtlSubAuthoritySid(Sid, 0) == Rid;
}


/**
 * @brief Checks the logon right of the logon type and its deny right.
 *
 * SYSTEM, the service accounts and the window manager and font driver
 * accounts hold fixed rights whatever the policy grants them.
 */
static
NTSTATUS
LsapVerifyLogonRights(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PVOID TokenInformation,
    _In_ LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _In_ ULONG SystemAccess)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PSID User;
    ULONG Allow;
    ULONG Deny;

    if (TokenInformationType != LsaTokenInformationV1)
        return STATUS_SUCCESS;

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;
    User = TokenInfo1->User.User.Sid;

    if (LsapIsNtAuthoritySid(User, SECURITY_LOCAL_SYSTEM_RID))
    {
        SystemAccess = SECURITY_ACCESS_INTERACTIVE_LOGON | SECURITY_ACCESS_NETWORK_LOGON |
                       SECURITY_ACCESS_BATCH_LOGON | SECURITY_ACCESS_SERVICE_LOGON |
                       SECURITY_ACCESS_PROXY_LOGON | SECURITY_ACCESS_REMOTE_INTERACTIVE_LOGON;
    }
    else if (LsapIsNtAuthoritySid(User, SECURITY_LOCAL_SERVICE_RID) ||
             LsapIsNtAuthoritySid(User, SECURITY_NETWORK_SERVICE_RID) ||
             LsapIsNtAuthoritySid(User, SECURITY_IUSER_RID))
    {
        SystemAccess = SECURITY_ACCESS_SERVICE_LOGON;
    }
    else if (*RtlSubAuthorityCountSid(User) != 0 &&
             (*RtlSubAuthoritySid(User, 0) == 90 || *RtlSubAuthoritySid(User, 0) == 96))
    {
        SystemAccess = SECURITY_ACCESS_INTERACTIVE_LOGON;
    }

    switch (LogonType)
    {
        case Interactive:
        case Unlock:
        case CachedInteractive:
            Allow = SECURITY_ACCESS_INTERACTIVE_LOGON;
            Deny = SECURITY_ACCESS_DENY_INTERACTIVE_LOGON;
            break;

        case Network:
        case NetworkCleartext:
            Allow = SECURITY_ACCESS_NETWORK_LOGON;
            Deny = SECURITY_ACCESS_DENY_NETWORK_LOGON;
            break;

        case Batch:
            Allow = SECURITY_ACCESS_BATCH_LOGON;
            Deny = SECURITY_ACCESS_DENY_BATCH_LOGON;
            break;

        case Service:
            Allow = SECURITY_ACCESS_SERVICE_LOGON;
            Deny = SECURITY_ACCESS_DENY_SERVICE_LOGON;
            break;

        case RemoteInteractive:
            Allow = SECURITY_ACCESS_REMOTE_INTERACTIVE_LOGON;
            Deny = SECURITY_ACCESS_DENY_REMOTE_INTERACTIVE_LOGON;
            break;

        case NewCredentials:
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    if (!(SystemAccess & Allow) || (SystemAccess & Deny))
    {
        WARN("Logon type %d not granted (access 0x%lx)\n", LogonType, SystemAccess);
        return STATUS_LOGON_TYPE_NOT_GRANTED;
    }

    return STATUS_SUCCESS;
}


static
VOID
LsapFreePrimaryCredentials(
    _Inout_ PLSAP_PRIMARY_CRED Credentials)
{
    PUNICODE_STRING Strings[] =
    {
        &Credentials->DownlevelName,
        &Credentials->DomainName,
        &Credentials->Password,
        &Credentials->OldPassword,
        &Credentials->DnsDomainName,
        &Credentials->Upn,
        &Credentials->LogonServer
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Strings); i++)
    {
        if (Strings[i]->Buffer == NULL)
            continue;

        RtlSecureZeroMemory(Strings[i]->Buffer, Strings[i]->MaximumLength);
        LsapFreeHeap(Strings[i]->Buffer);
        Strings[i]->Buffer = NULL;
    }

    if (Credentials->UserSid != NULL)
    {
        LsapFreeHeap(Credentials->UserSid);
        Credentials->UserSid = NULL;
    }
}


/*
 * Creates the filtered half of a split token in a logon session of its own
 * and links it with the full token. The filtered token runs at LimitedRid
 * and gets a default DACL for the user, SYSTEM and the logon SID.
 */
static
NTSTATUS
LsapCreateLimitedToken(
    _In_ PLSA_API_MSG RequestMsg,
    _In_ PLSAP_LOGON_CONTEXT LogonContext,
    _In_ PLSA_TOKEN_INFORMATION_V1 TokenInfo1,
    _In_ ULONG LimitedRid,
    _In_ HANDLE FullToken,
    _Out_ PLUID LimitedLogonId,
    _Out_ PHANDLE LimitedToken)
{
    static SID_IDENTIFIER_AUTHORITY LabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    PROCESS_SESSION_INFORMATION ClientSession;
    TOKEN_PRIVILEGES NoPrivileges = {0};
    TOKEN_DEFAULT_DACL DefaultDacl = {NULL};
    TOKEN_LINKED_TOKEN Link;
    PSECURITY_DESCRIPTOR TokenSd = NULL;
    ULONG TokenSdSize;
    PTOKEN_GROUPS Groups = NULL;
    PSID LabelSid = NULL;
    HANDLE LuaToken = NULL;
    HANDLE Filtered = NULL;
    BOOLEAN SessionCreated = FALSE;
    ULONG Count;
    NTSTATUS Status;

    *LimitedToken = NULL;

    Status = NtAllocateLocallyUniqueId(LimitedLogonId);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LsapCreateLogonSession(LimitedLogonId);
    if (!NT_SUCCESS(Status))
        return Status;
    SessionCreated = TRUE;

    /* Same groups, with the label LsapAddIntegrityGroup appended swapped for the filtered level */
    Count = TokenInfo1->Groups ? TokenInfo1->Groups->GroupCount : 0;
    Groups = RtlAllocateHeap(RtlGetProcessHeap(), 0, FIELD_OFFSET(TOKEN_GROUPS, Groups[Count + 1]));
    if (Groups == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Groups->GroupCount = Count;
    if (Count)
        RtlCopyMemory(Groups->Groups, TokenInfo1->Groups->Groups, Count * sizeof(Groups->Groups[0]));

    if (LimitedRid != LSAP_NO_INTEGRITY_LABEL && Count != 0)
    {
        Status = RtlAllocateAndInitializeSid(&LabelAuthority, 1, LimitedRid, 0, 0, 0, 0, 0, 0, 0, &LabelSid);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Groups->Groups[Count - 1].Sid = LabelSid;
    }

    if (TokenInfo1->DefaultDacl.DefaultDacl != NULL)
    {
        Status = LsapBuildLimitedDefaultDacl(TokenInfo1->User.User.Sid,
                                             TokenInfo1->Groups,
                                             &DefaultDacl.DefaultDacl);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Status = LsapCreateTokenSd(&TokenInfo1->User, &TokenSd, &TokenSdSize);
    if (!NT_SUCCESS(Status))
        TokenSd = NULL;

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Qos.EffectiveOnly = FALSE;
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, TokenSd);
    ObjectAttributes.SecurityQualityOfService = &Qos;

    Status = NtCreateToken(&LuaToken,
                           TOKEN_ALL_ACCESS,
                           &ObjectAttributes,
                           TokenPrimary,
                           LimitedLogonId,
                           &TokenInfo1->ExpirationTime,
                           &TokenInfo1->User,
                           Groups,
                           TokenInfo1->Privileges ? TokenInfo1->Privileges : &NoPrivileges,
                           &TokenInfo1->Owner,
                           &TokenInfo1->PrimaryGroup,
                           &DefaultDacl,
                           &RequestMsg->LogonUser.Request.SourceContext);
    if (TokenSd != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenSd);
    if (!NT_SUCCESS(Status))
    {
        ERR("NtCreateToken for the filtered token failed (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    Status = LsapFilterElevatedToken(LuaToken, &Filtered);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Both halves live in the session of the caller */
    Status = NtQueryInformationProcess(LogonContext->ClientProcessHandle,
                                       ProcessSessionInformation,
                                       &ClientSession,
                                       sizeof(ClientSession),
                                       NULL);
    if (NT_SUCCESS(Status))
        Status = NtSetInformationToken(Filtered, TokenSessionId, &ClientSession.SessionId, sizeof(ULONG));
    if (NT_SUCCESS(Status))
        Status = NtSetInformationToken(FullToken, TokenSessionId, &ClientSession.SessionId, sizeof(ULONG));
    if (!NT_SUCCESS(Status))
        goto Quit;

    Link.LinkedToken = Filtered;
    Status = NtSetInformationToken(FullToken, TokenLinkedToken, &Link, sizeof(Link));
    if (!NT_SUCCESS(Status))
    {
        ERR("Linking the split token failed (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    *LimitedToken = Filtered;
    Filtered = NULL;

Quit:
    if (Filtered != NULL)
        NtClose(Filtered);
    if (LuaToken != NULL)
        NtClose(LuaToken);
    if (DefaultDacl.DefaultDacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, DefaultDacl.DefaultDacl);
    if (LabelSid != NULL)
        RtlFreeSid(LabelSid);
    if (Groups != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
    if (!NT_SUCCESS(Status) && SessionCreated)
        LsapDeleteLogonSession(LimitedLogonId);

    return Status;
}


/**
 * @brief Frees token information returned by a package.
 */
static
VOID
LsapFreeTokenInformation(
    _In_ LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _In_opt_ PVOID TokenInformation)
{
    PLSA_TOKEN_INFORMATION_NULL TokenInfo0;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups = NULL;
    ULONG i;

    if (TokenInformation == NULL)
        return;

    if (TokenInformationType == LsaTokenInformationNull)
    {
        TokenInfo0 = (PLSA_TOKEN_INFORMATION_NULL)TokenInformation;
        Groups = TokenInfo0->Groups;
    }
    else if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;
        Groups = TokenInfo1->Groups;

        if (TokenInfo1->User.User.Sid != NULL)
            LsapFreeHeap(TokenInfo1->User.User.Sid);
        if (TokenInfo1->PrimaryGroup.PrimaryGroup != NULL)
            LsapFreeHeap(TokenInfo1->PrimaryGroup.PrimaryGroup);
        if (TokenInfo1->Privileges != NULL)
            LsapFreeHeap(TokenInfo1->Privileges);
        if (TokenInfo1->Owner.Owner != NULL)
            LsapFreeHeap(TokenInfo1->Owner.Owner);
        if (TokenInfo1->DefaultDacl.DefaultDacl != NULL)
            LsapFreeHeap(TokenInfo1->DefaultDacl.DefaultDacl);
    }
    else
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        return;
    }

    if (Groups != NULL)
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if (Groups->Groups[i].Sid != NULL)
                LsapFreeHeap(Groups->Groups[i].Sid);
        }

        LsapFreeHeap(Groups);
    }

    LsapFreeHeap(TokenInformation);
}


NTSTATUS
LsapLogonUser(PLSA_API_MSG RequestMsg,
              PLSAP_LOGON_CONTEXT LogonContext)
{
    PAUTH_PACKAGE Package;
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    LSA_TOKEN_INFORMATION_TYPE TokenInformationType;
    PVOID TokenInformation = NULL;
    PLSA_TOKEN_INFORMATION_NULL TokenInfo0 = NULL;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1 = NULL;
    PUNICODE_STRING AccountName = NULL;
    PUNICODE_STRING AuthenticatingAuthority = NULL;
    PUNICODE_STRING MachineName = NULL;
    PVOID LocalAuthInfo = NULL;
    PTOKEN_GROUPS LocalGroups = NULL;
    HANDLE TokenHandle = NULL;
    ULONG i;
    ULONG PackageId;
    SECURITY_LOGON_TYPE LogonType;
    NTSTATUS Status;

    PUNICODE_STRING UserName = NULL;
    PUNICODE_STRING LogonDomainName = NULL;
    UNICODE_STRING EmptyName = {0, 0, NULL};
    LSAP_PRIMARY_CRED PrimaryCredentials;
    LSAP_PRIMARY_CRED Accepted;
    PVOID SupplementalCredentials = NULL;
    TOKEN_TYPE TokenType;
    ULONG FullRid = LSAP_NO_INTEGRITY_LABEL;
    ULONG LimitedRid = LSAP_NO_INTEGRITY_LABEL;
    BOOLEAN SplitToken = FALSE;
    HANDLE LimitedToken = NULL;
    BOOLEAN SplitLogonType;
    LUID FullLogonId = {0, 0};
    LUID LimitedLogonId = {0, 0};
    ULONG SystemAccess = 0;
//    UNICODE_STRING LogonServer;


    TRACE("LsapLogonUser(%p %p)\n", RequestMsg, LogonContext);

    PackageId = RequestMsg->LogonUser.Request.AuthenticationPackage;
    LogonType = RequestMsg->LogonUser.Request.LogonType;

    RtlZeroMemory(&PrimaryCredentials, sizeof(PrimaryCredentials));

    /* Get the right authentication package */
    Package = LsapGetAuthenticationPackage(PackageId);
    if (Package == NULL)
    {
        ERR("LsapGetAuthenticationPackage() failed to find a package\n");
        return STATUS_NO_SUCH_PACKAGE;
    }

    if (RequestMsg->LogonUser.Request.AuthenticationInformationLength > 0)
    {
        /* Allocate the local authentication info buffer */
        LocalAuthInfo = RtlAllocateHeap(RtlGetProcessHeap(),
                                        HEAP_ZERO_MEMORY,
                                        RequestMsg->LogonUser.Request.AuthenticationInformationLength);
        if (LocalAuthInfo == NULL)
        {
            ERR("RtlAllocateHeap() failed\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        /* Read the authentication info from the callers address space */
        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     RequestMsg->LogonUser.Request.AuthenticationInformation,
                                     LocalAuthInfo,
                                     RequestMsg->LogonUser.Request.AuthenticationInformationLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
        {
            ERR("NtReadVirtualMemory() failed (Status 0x%08lx)\n", Status);
            RtlFreeHeap(RtlGetProcessHeap(), 0, LocalAuthInfo);
            return Status;
        }
    }

    if (RequestMsg->LogonUser.Request.LocalGroupsCount > 0)
    {
        Status = LsapCopyLocalGroups(LogonContext,
                                     RequestMsg->LogonUser.Request.LocalGroups,
                                     RequestMsg->LogonUser.Request.LocalGroupsCount,
                                     &LocalGroups);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapCopyLocalGroups failed (Status 0x%08lx)\n", Status);
            goto done;
        }

        TRACE("GroupCount: %lu\n", LocalGroups->GroupCount);
    }
    else
    {
        Status = LsapBuildDefaultLocalGroups(LogonType, &LocalGroups);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapBuildDefaultLocalGroups failed (Status 0x%08lx)\n", Status);
            goto done;
        }
    }

    LsapBeginCall(RequestMsg, LogonContext);

    if (Package->LsaApLogonUserEx2 != NULL)
    {
        Status = Package->LsaApLogonUserEx2((PLSA_CLIENT_REQUEST)LogonContext,
                                            RequestMsg->LogonUser.Request.LogonType,
                                            LocalAuthInfo,
                                            RequestMsg->LogonUser.Request.AuthenticationInformation,
                                            RequestMsg->LogonUser.Request.AuthenticationInformationLength,
                                            &RequestMsg->LogonUser.Reply.ProfileBuffer,
                                            &RequestMsg->LogonUser.Reply.ProfileBufferLength,
                                            &RequestMsg->LogonUser.Reply.LogonId,
                                            &RequestMsg->LogonUser.Reply.SubStatus,
                                            &TokenInformationType,
                                            &TokenInformation,
                                            &AccountName,
                                            &AuthenticatingAuthority,
                                            &MachineName,
                                            &PrimaryCredentials,
                                            &SupplementalCredentials);
    }
    else if (Package->LsaApLogonUserEx != NULL)
    {
        Status = Package->LsaApLogonUserEx((PLSA_CLIENT_REQUEST)LogonContext,
                                           RequestMsg->LogonUser.Request.LogonType,
                                           LocalAuthInfo,
                                           RequestMsg->LogonUser.Request.AuthenticationInformation,
                                           RequestMsg->LogonUser.Request.AuthenticationInformationLength,
                                           &RequestMsg->LogonUser.Reply.ProfileBuffer,
                                           &RequestMsg->LogonUser.Reply.ProfileBufferLength,
                                           &RequestMsg->LogonUser.Reply.LogonId,
                                           &RequestMsg->LogonUser.Reply.SubStatus,
                                           &TokenInformationType,
                                           &TokenInformation,
                                           &AccountName,
                                           &AuthenticatingAuthority,
                                           &MachineName);
    }
    else
    {
        Status = Package->LsaApLogonUser((PLSA_CLIENT_REQUEST)LogonContext,
                                         RequestMsg->LogonUser.Request.LogonType,
                                         LocalAuthInfo,
                                         RequestMsg->LogonUser.Request.AuthenticationInformation,
                                         RequestMsg->LogonUser.Request.AuthenticationInformationLength,
                                         &RequestMsg->LogonUser.Reply.ProfileBuffer,
                                         &RequestMsg->LogonUser.Reply.ProfileBufferLength,
                                         &RequestMsg->LogonUser.Reply.LogonId,
                                         &RequestMsg->LogonUser.Reply.SubStatus,
                                         &TokenInformationType,
                                         &TokenInformation,
                                         &AccountName,
                                         &AuthenticatingAuthority);
    }

    LsapEndCall();

    if (!NT_SUCCESS(Status))
    {
        ERR("LsaApLogonUser/Ex/2 failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    if (LocalGroups != NULL && LocalGroups->GroupCount > 0)
    {
        /* Add local groups to the token information */
        Status = LsapAddLocalGroups(TokenInformation,
                                    TokenInformationType,
                                    LocalGroups);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapAddLocalGroupsToTokenInfo() failed (Status 0x%08lx)\n", Status);
            goto done;
        }
    }

    Status = LsapAddDefaultGroups(TokenInformation,
                                  TokenInformationType,
                                  LogonType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddDefaultGroups() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapAddSamGroups(TokenInformation,
                              TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddSamGroups() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapSetTokenOwner(TokenInformation,
                               TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapSetTokenOwner() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapAddTokenDefaultDacl(TokenInformation,
                                     TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddTokenDefaultDacl() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapSetPrivileges(TokenInformation,
                               TokenInformationType,
                               &SystemAccess);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapSetPrivileges() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapVerifyLogonRights(LogonType,
                                   TokenInformation,
                                   TokenInformationType,
                                   SystemAccess);
    if (!NT_SUCCESS(Status))
        goto done;

    /* The level depends on the privileges, so it is chosen last */
    Status = LsapAddIntegrityGroup(TokenInformation,
                                   TokenInformationType,
                                   &FullRid,
                                   &LimitedRid);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddIntegrityGroup() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    if (TokenInformationType == LsaTokenInformationNull)
    {
        TOKEN_USER TokenUser;
        TOKEN_PRIMARY_GROUP TokenPrimaryGroup;
        TOKEN_GROUPS NoGroups = {0};
        TOKEN_PRIVILEGES NoPrivileges = {0};

        TokenInfo0 = (PLSA_TOKEN_INFORMATION_NULL)TokenInformation;

        TokenUser.User.Sid = LsapWorldSid;
        TokenUser.User.Attributes = 0;
        TokenPrimaryGroup.PrimaryGroup = LsapWorldSid;

        Qos.Length = sizeof(SECURITY_QUALITY_OF_SERVICE);
        Qos.ImpersonationLevel = SecurityImpersonation;
        Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Qos.EffectiveOnly = TRUE;

        ObjectAttributes.Length = sizeof(OBJECT_ATTRIBUTES);
        ObjectAttributes.RootDirectory = NULL;
        ObjectAttributes.ObjectName = NULL;
        ObjectAttributes.Attributes = 0;
        ObjectAttributes.SecurityDescriptor = NULL;
        ObjectAttributes.SecurityQualityOfService = &Qos;

        /* Create the logon token */
        Status = NtCreateToken(&TokenHandle,
                               TOKEN_ALL_ACCESS,
                               &ObjectAttributes,
                               TokenImpersonation,
                               &RequestMsg->LogonUser.Reply.LogonId,
                               &TokenInfo0->ExpirationTime,
                               &TokenUser,
                               &NoGroups,
                               &NoPrivileges,
                               NULL,
                               &TokenPrimaryGroup,
                               NULL,
                               &RequestMsg->LogonUser.Request.SourceContext);
    }
    else if (TokenInformationType == LsaTokenInformationV1)
    {
        TOKEN_PRIVILEGES NoPrivileges = {0};
        PSECURITY_DESCRIPTOR TokenSd;
        ULONG TokenSdSize;

        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        /* Set up a security descriptor for token object itself */
        Status = LsapCreateTokenSd(&TokenInfo1->User, &TokenSd, &TokenSdSize);
        if (!NT_SUCCESS(Status))
        {
            TokenSd = NULL;
        }

        /* Network logons get impersonation tokens, identification only for S4U without TCB */
        TokenType = TokenPrimary;
        if (LogonType == Network || LogonType == NetworkCleartext)
            TokenType = TokenImpersonation;

        Qos.Length = sizeof(SECURITY_QUALITY_OF_SERVICE);
        Qos.ImpersonationLevel = SecurityImpersonation;
        if (TokenType == TokenImpersonation &&
            (PrimaryCredentials.Flags & LSAP_PRIMARY_CRED_NO_TCB))
        {
            Qos.ImpersonationLevel = SecurityIdentification;
        }
        Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
        Qos.EffectiveOnly = FALSE;

        ObjectAttributes.Length = sizeof(OBJECT_ATTRIBUTES);
        ObjectAttributes.RootDirectory = NULL;
        ObjectAttributes.ObjectName = NULL;
        ObjectAttributes.Attributes = 0;
        ObjectAttributes.SecurityDescriptor = TokenSd;
        ObjectAttributes.SecurityQualityOfService = &Qos;

        /* Create the logon token */
        Status = NtCreateToken(&TokenHandle,
                               TOKEN_ALL_ACCESS,
                               &ObjectAttributes,
                               TokenType,
                               &RequestMsg->LogonUser.Reply.LogonId,
                               &TokenInfo1->ExpirationTime,
                               &TokenInfo1->User,
                               TokenInfo1->Groups,
                               TokenInfo1->Privileges ? TokenInfo1->Privileges : &NoPrivileges,
                               &TokenInfo1->Owner,
                               &TokenInfo1->PrimaryGroup,
                               &TokenInfo1->DefaultDacl,
                               &RequestMsg->LogonUser.Request.SourceContext);

        /* Free the allocated security descriptor */
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenSd);

        if (!NT_SUCCESS(Status))
        {
            ERR("NtCreateToken failed (Status 0x%08lx)\n", Status);
            goto done;
        }

        /* An elevated account that UAC covers gets a filtered twin on interactive logons */
        SplitLogonType = (TokenType == TokenPrimary &&
                          (LogonType == Interactive || LogonType == RemoteInteractive ||
                           LogonType == CachedInteractive || LogonType == CachedRemoteInteractive));
        if (SplitLogonType || FullRid == SECURITY_MANDATORY_MEDIUM_RID)
        {
            Status = LsapShouldSplitToken(TokenInfo1->User.User.Sid, TokenHandle, &SplitToken);
            if (!NT_SUCCESS(Status))
                goto done;
        }

        if (SplitToken && FullRid == SECURITY_MANDATORY_MEDIUM_RID)
        {
            Status = LsapSetMediumPlusIntegrity(TokenHandle);
            if (!NT_SUCCESS(Status))
                goto done;
        }

        if (SplitToken && SplitLogonType)
        {
            Status = LsapCreateLimitedToken(RequestMsg,
                                            LogonContext,
                                            TokenInfo1,
                                            LimitedRid,
                                            TokenHandle,
                                            &LimitedLogonId,
                                            &LimitedToken);
            if (!NT_SUCCESS(Status))
                goto done;
            /* The filtered session hands out the full token on request */
            Status = LsapSetFullToken(&LimitedLogonId, TokenHandle);
            if (!NT_SUCCESS(Status))
                goto done;
        }
    }
    else
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        Status = STATUS_NOT_IMPLEMENTED;
        goto done;
    }

    /* The package reports the names it authenticated */
    UserName = (AccountName != NULL) ? AccountName : &EmptyName;
    LogonDomainName = (AuthenticatingAuthority != NULL) ? AuthenticatingAuthority : &EmptyName;

    Status = LsapSetLogonSessionData(&RequestMsg->LogonUser.Reply.LogonId,
                                     LogonType,
                                     UserName,
                                     LogonDomainName,
                                     TokenInfo1->User.User.Sid);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapSetLogonSessionData failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    /* The caller gets the filtered token and its logon session */
    FullLogonId = RequestMsg->LogonUser.Reply.LogonId;
    if (LimitedToken != NULL)
    {
        Status = LsapSetLogonSessionData(&LimitedLogonId,
                                         LogonType,
                                         UserName,
                                         LogonDomainName,
                                         TokenInfo1->User.User.Sid);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapSetLogonSessionData failed (Status 0x%08lx)\n", Status);
            goto done;
        }

        NtClose(TokenHandle);
        TokenHandle = LimitedToken;
        LimitedToken = NULL;
        RequestMsg->LogonUser.Reply.LogonId = LimitedLogonId;
    }

    /* Security packages see the credentials of every logon but network ones */
    if (LogonType != Network)
    {
        Accepted = PrimaryCredentials;
        if (LogonType != Unlock)
        {
            Accepted.LogonId = FullLogonId;
            Accepted.DomainName = *LogonDomainName;
            Accepted.DownlevelName = *UserName;
        }
        LsapSspAcceptCredentials(LogonType, UserName, &Accepted);

        /* The filtered half runs the user's programs and needs them too */
        if (!RtlEqualLuid(&RequestMsg->LogonUser.Reply.LogonId, &FullLogonId))
        {
            Accepted.LogonId = RequestMsg->LogonUser.Reply.LogonId;
            LsapSspAcceptCredentials(LogonType, UserName, &Accepted);
        }
        RtlSecureZeroMemory(&Accepted, sizeof(Accepted));
    }

    /*
     * Duplicate the token handle into the client process.
     * This must be the last step because we cannot
     * close the duplicated token handle in case something fails.
     */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               TokenHandle,
                               LogonContext->ClientProcessHandle,
                               &RequestMsg->LogonUser.Reply.Token,
                               0,
                               0,
                               DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES | DUPLICATE_CLOSE_SOURCE);
    if (!NT_SUCCESS(Status))
    {
        ERR("NtDuplicateObject failed (Status 0x%08lx)\n", Status);
        goto done;
    }

done:
    if (!NT_SUCCESS(Status))
    {
        /* The package only knows the logon session it created */
        if (LimitedLogonId.LowPart != 0 || LimitedLogonId.HighPart != 0)
        {
            if (RtlEqualLuid(&RequestMsg->LogonUser.Reply.LogonId, &LimitedLogonId))
                RequestMsg->LogonUser.Reply.LogonId = FullLogonId;
            LsapDeleteLogonSession(&LimitedLogonId);
        }

        /* The fixed system sessions outlive any single logon */
        if (!LsapIsBuiltinLogonId(&RequestMsg->LogonUser.Reply.LogonId))
        {
            /* Notify the authentification package of the failure */
            Package->LsaApLogonTerminated(&RequestMsg->LogonUser.Reply.LogonId);

            /* Delete the logon session */
            LsapDeleteLogonSession(&RequestMsg->LogonUser.Reply.LogonId);
        }

        /* Release the profile buffer */
        LsapFreeClientBuffer((PLSA_CLIENT_REQUEST)LogonContext,
                             RequestMsg->LogonUser.Reply.ProfileBuffer);
        RequestMsg->LogonUser.Reply.ProfileBuffer = NULL;
    }

    if (TokenHandle != NULL)
        NtClose(TokenHandle);

    if (LimitedToken != NULL)
        NtClose(LimitedToken);

    /* Free the local groups */
    if (LocalGroups != NULL)
    {
        for (i = 0; i < LocalGroups->GroupCount; i++)
        {
            if (LocalGroups->Groups[i].Sid != NULL)
                RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups->Groups[i].Sid);
        }

        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups);
    }

    /* Free the local authentication info buffer */
    if (LocalAuthInfo != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalAuthInfo);

    /* Free what the package put into the credentials */
    LsapFreePrimaryCredentials(&PrimaryCredentials);
    if (SupplementalCredentials != NULL)
        LsapFreeHeap(SupplementalCredentials);

    /* Free the token information */
    LsapFreeTokenInformation(TokenInformationType, TokenInformation);

    /* Free the account name */
    if (AccountName != NULL)
    {
        if (AccountName->Buffer != NULL)
            LsapFreeHeap(AccountName->Buffer);

        LsapFreeHeap(AccountName);
    }

    /* Free the authentication authority */
    if (AuthenticatingAuthority != NULL)
    {
        if (AuthenticatingAuthority->Buffer != NULL)
            LsapFreeHeap(AuthenticatingAuthority->Buffer);

        LsapFreeHeap(AuthenticatingAuthority);
    }

    /* Free the machine name */
    if (MachineName != NULL)
    {
        if (MachineName->Buffer != NULL)
            LsapFreeHeap(MachineName->Buffer);

        LsapFreeHeap(MachineName);
    }

    TRACE("LsapLogonUser done (Status 0x%08lx)\n", Status);

    return Status;
}

/**
 * @brief Makes a security package call current and saves the previous one.
 *
 * Calls nest when a package inside LSA calls another package through SSPI.
 */
VOID
LsapPushCallContext(
    _In_ PLSAP_LOGON_CONTEXT LogonContext,
    _In_ PCLIENT_ID ClientId,
    _Out_ PLSAP_SAVED_CALL SavedCall)
{
    SavedCall->Context = CurrentCallContext;
    SavedCall->Client = CurrentCallClient;
    SavedCall->Thread = CurrentCallThread;

    CurrentCallContext = LogonContext;
    CurrentCallClient = *ClientId;
    CurrentCallThread = NtCurrentTeb()->ClientId.UniqueThread;
}


VOID
LsapPopCallContext(
    _In_ PLSAP_SAVED_CALL SavedCall)
{
    CurrentCallContext = SavedCall->Context;
    CurrentCallClient = SavedCall->Client;
    CurrentCallThread = SavedCall->Thread;
}


PLSAP_LOGON_CONTEXT
LsapGetCurrentCallContext(VOID)
{
    if (CurrentCallThread != NtCurrentTeb()->ClientId.UniqueThread)
        return NULL;

    return CurrentCallContext;
}


/**
 * @brief Returns the dispatch table handed to authentication packages.
 *
 * Its leading entries match LSA_SECPKG_FUNCTION_TABLE up to GetCallInfo.
 */
PVOID
LsapGetPackageDispatchTable(VOID)
{
    return &DispatchTable;
}


/**
 * @brief Builds a token for a logon session a security package created.
 *
 * Runs the same group, privilege and integrity steps as LsaLogonUser and
 * takes ownership of the token information.
 */
NTSTATUS
NTAPI
LsapCreateTokenEx(
    _In_ PLUID LogonId,
    _In_ PTOKEN_SOURCE TokenSource,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ SECURITY_IMPERSONATION_LEVEL ImpersonationLevel,
    _In_ LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _In_ PVOID TokenInformation,
    _In_opt_ PTOKEN_GROUPS TokenGroups,
    _In_opt_ PUNICODE_STRING Workstation,
    _In_opt_ PUNICODE_STRING ProfilePath,
    _In_opt_ PVOID SessionInformation,
    _In_ ULONG SessionInformationType,
    _Out_ PHANDLE Token,
    _Out_ PNTSTATUS SubStatus)
{
    PLSAP_PRIMARY_CRED PrimaryCred = SessionInformation;
    UNICODE_STRING EmptyName = {0, 0, NULL};
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PLSA_TOKEN_INFORMATION_NULL TokenInfo0;
    TOKEN_PRIVILEGES NoPrivileges = {0};
    TOKEN_GROUPS NoGroups = {0};
    TOKEN_USER TokenUser;
    TOKEN_PRIMARY_GROUP TokenPrimaryGroup;
    PSECURITY_DESCRIPTOR TokenSd = NULL;
    ULONG TokenSdSize;
    ULONG FullRid;
    ULONG LimitedRid;
    ULONG SystemAccess = 0;
    TOKEN_TYPE TokenType;
    HANDLE TokenHandle = NULL;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Workstation);
    UNREFERENCED_PARAMETER(ProfilePath);

    *Token = NULL;
    *SubStatus = STATUS_SUCCESS;

    if (SessionInformationType != 0)
    {
        LsapFreeTokenInformation(TokenInformationType, TokenInformation);
        return STATUS_INVALID_PARAMETER;
    }

    TokenType = (LogonType == Network || LogonType == NetworkCleartext) ? TokenImpersonation : TokenPrimary;

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = ImpersonationLevel;
    Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Qos.EffectiveOnly = FALSE;

    if (TokenInformationType == LsaTokenInformationNull)
    {
        TokenInfo0 = TokenInformation;

        TokenUser.User.Sid = LsapWorldSid;
        TokenUser.User.Attributes = 0;
        TokenPrimaryGroup.PrimaryGroup = LsapWorldSid;
        Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Qos.EffectiveOnly = TRUE;

        InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
        ObjectAttributes.SecurityQualityOfService = &Qos;

        Status = NtCreateToken(&TokenHandle,
                               TOKEN_ALL_ACCESS,
                               &ObjectAttributes,
                               TokenImpersonation,
                               LogonId,
                               &TokenInfo0->ExpirationTime,
                               &TokenUser,
                               TokenInfo0->Groups ? TokenInfo0->Groups : &NoGroups,
                               &NoPrivileges,
                               NULL,
                               &TokenPrimaryGroup,
                               NULL,
                               TokenSource);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Status = LsapSetLogonSessionData(LogonId, LogonType, &EmptyName, &EmptyName, LsapWorldSid);
        goto Quit;
    }

    if (TokenInformationType != LsaTokenInformationV1)
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        Status = STATUS_NOT_IMPLEMENTED;
        goto Quit;
    }

    if (TokenGroups != NULL && TokenGroups->GroupCount != 0)
    {
        Status = LsapAddLocalGroups(TokenInformation, TokenInformationType, TokenGroups);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Status = LsapAddDefaultGroups(TokenInformation, TokenInformationType, LogonType);
    if (NT_SUCCESS(Status))
        Status = LsapAddSamGroups(TokenInformation, TokenInformationType);
    if (NT_SUCCESS(Status))
        Status = LsapSetTokenOwner(TokenInformation, TokenInformationType);
    if (NT_SUCCESS(Status))
        Status = LsapAddTokenDefaultDacl(TokenInformation, TokenInformationType);
    if (NT_SUCCESS(Status))
        Status = LsapSetPrivileges(TokenInformation, TokenInformationType, &SystemAccess);
    if (NT_SUCCESS(Status))
        Status = LsapVerifyLogonRights(LogonType, TokenInformation, TokenInformationType, SystemAccess);
    if (NT_SUCCESS(Status))
        Status = LsapAddIntegrityGroup(TokenInformation, TokenInformationType, &FullRid, &LimitedRid);
    if (!NT_SUCCESS(Status))
        goto Quit;

    TokenInfo1 = TokenInformation;

    if (!NT_SUCCESS(LsapCreateTokenSd(&TokenInfo1->User, &TokenSd, &TokenSdSize)))
        TokenSd = NULL;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, TokenSd);
    ObjectAttributes.SecurityQualityOfService = &Qos;

    Status = NtCreateToken(&TokenHandle,
                           TOKEN_ALL_ACCESS,
                           &ObjectAttributes,
                           TokenType,
                           LogonId,
                           &TokenInfo1->ExpirationTime,
                           &TokenInfo1->User,
                           TokenInfo1->Groups,
                           TokenInfo1->Privileges ? TokenInfo1->Privileges : &NoPrivileges,
                           &TokenInfo1->Owner,
                           &TokenInfo1->PrimaryGroup,
                           &TokenInfo1->DefaultDacl,
                           TokenSource);
    if (TokenSd != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenSd);
    if (!NT_SUCCESS(Status))
    {
        ERR("NtCreateToken failed (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    Status = LsapSetLogonSessionData(LogonId,
                                     LogonType,
                                     PrimaryCred ? &PrimaryCred->DownlevelName : &EmptyName,
                                     PrimaryCred ? &PrimaryCred->DomainName : &EmptyName,
                                     TokenInfo1->User.User.Sid);

Quit:
    if (NT_SUCCESS(Status))
    {
        *Token = TokenHandle;
        TokenHandle = NULL;
    }
    else
    {
        *SubStatus = Status;
    }

    if (TokenHandle != NULL)
        NtClose(TokenHandle);

    LsapFreeTokenInformation(TokenInformationType, TokenInformation);
    return Status;
}

/* EOF */
