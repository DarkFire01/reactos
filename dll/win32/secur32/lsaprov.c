/*
 * PROJECT:     ReactOS Security Support Provider Interface
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SSPI provider for the security packages that live in LSA
 */

#include "precomp.h"

#include <ndk/lpctypes.h>
#include <ndk/lpcfuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/kefuncs.h>
#include <ntsecapi.h>
#include <ntsecpkg.h>
#include <lsass/lsass.h>
#include <lsass/lsasspi.h>

#include <wine/debug.h>
WINE_DEFAULT_DEBUG_CHANNEL(secur32);

#define LSAP_HANDLE_TAG     0x4C53414C

#ifndef SECPKG_USERMODEINIT_NAME
#define SECPKG_USERMODEINIT_NAME "SpUserModeInitialize"
#endif
#define LSAP_MAX_BUFFERS    16

typedef NTSTATUS (NTAPI *PLSA_SSPI_DIRECT_CALL)(ULONG, PVOID, ULONG, PVOID*, PULONG);

/* One LSA package as seen from this process */
typedef struct _LSAP_CLIENT_PACKAGE
{
    ULONG PackageId;
    SecPkgInfoW Info;
    PWSTR DllName;
    BOOLEAN UserTried;
    HMODULE UserModule;
    PSECPKG_USER_FUNCTION_TABLE UserTable;
} LSAP_CLIENT_PACKAGE, *PLSAP_CLIENT_PACKAGE;

typedef struct _LSAP_CLIENT_CREDENTIAL
{
    ULONG64 Handle;
    PLSAP_CLIENT_PACKAGE Package;
} LSAP_CLIENT_CREDENTIAL, *PLSAP_CLIENT_CREDENTIAL;

typedef struct _LSAP_CLIENT_CONTEXT
{
    ULONG64 Handle;
    PLSAP_CLIENT_PACKAGE Package;
    BOOLEAN Mapped;
} LSAP_CLIENT_CONTEXT, *PLSAP_CLIENT_CONTEXT;

typedef struct _LSAP_REQUEST
{
    PUCHAR Data;
    ULONG Length;
    ULONG Capacity;
} LSAP_REQUEST, *PLSAP_REQUEST;

static HANDLE LsapSspiPort;
static PLSA_SSPI_DIRECT_CALL LsapDirectCall;
static PLSAP_CLIENT_PACKAGE LsapPackages;
static ULONG LsapPackageCount;
static RTL_CRITICAL_SECTION LsapUserLock;
static SECPKG_DLL_FUNCTIONS LsapDllFunctions;


/* HELPERS ******************************************************************/

static
PVOID
NTAPI
LsapClientAllocateHeap(
    _In_ ULONG Length)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length);
}


static
VOID
NTAPI
LsapClientFreeHeap(
    _In_ PVOID Base)
{
    HeapFree(GetProcessHeap(), 0, Base);
}


static
SECURITY_STATUS
LsapMapStatus(
    _In_ NTSTATUS Status)
{
    /* Packages may already answer in SSPI terms */
    if (NT_SUCCESS(Status) || HRESULT_FACILITY(Status) == FACILITY_SECURITY)
        return (SECURITY_STATUS)Status;

    /* Callers read the original status back through RtlGetLastNtStatus */
    RtlSetLastWin32ErrorAndNtStatusFromNtStatus(Status);

    switch (Status)
    {
        case STATUS_NO_MEMORY:
        case STATUS_INSUFFICIENT_RESOURCES:
            return SEC_E_INSUFFICIENT_MEMORY;

        case STATUS_INVALID_HANDLE:
            return SEC_E_INVALID_HANDLE;

        case STATUS_NOT_SUPPORTED:
        case STATUS_NOT_IMPLEMENTED:
        case STATUS_INVALID_SYSTEM_SERVICE:
            return SEC_E_UNSUPPORTED_FUNCTION;

        case STATUS_BUFFER_TOO_SMALL:
            return SEC_E_BUFFER_TOO_SMALL;

        case STATUS_INVALID_PARAMETER:
            return SEC_E_INVALID_TOKEN;

        case STATUS_LOGON_FAILURE:
        case STATUS_WRONG_PASSWORD:
        case STATUS_NO_SUCH_USER:
        case STATUS_ACCOUNT_RESTRICTION:
        case STATUS_ACCOUNT_DISABLED:
        case STATUS_ACCOUNT_LOCKED_OUT:
        case STATUS_ACCOUNT_EXPIRED:
        case STATUS_INVALID_LOGON_HOURS:
        case STATUS_INVALID_WORKSTATION:
        case STATUS_LOGON_TYPE_NOT_GRANTED:
        case STATUS_ACCESS_DENIED:
        case STATUS_PASSWORD_EXPIRED:
        case STATUS_PASSWORD_MUST_CHANGE:
            return SEC_E_LOGON_DENIED;

        case STATUS_TIME_DIFFERENCE_AT_DC:
            return SEC_E_TIME_SKEW;

        case STATUS_NO_SUCH_PACKAGE:
            return SEC_E_SECPKG_NOT_FOUND;
    }

    return SEC_E_INTERNAL_ERROR;
}


static
BOOLEAN
LsapRequestReserve(
    _Inout_ PLSAP_REQUEST Request,
    _In_ ULONG Length,
    _Out_opt_ PULONG Offset)
{
    ULONG Start = (Request->Length + 7) & ~7UL;
    ULONG Needed;
    PUCHAR Data;

    if (Start < Request->Length || Length > MAXULONG - Start)
        return FALSE;
    Needed = Start + Length;

    if (Needed > Request->Capacity)
    {
        ULONG Capacity = max(Needed, Request->Capacity * 2);

        Capacity = max(Capacity, 256);
        Data = Request->Data ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Request->Data, Capacity)
                             : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Capacity);
        if (Data == NULL)
            return FALSE;

        Request->Data = Data;
        Request->Capacity = Capacity;
    }

    Request->Length = Needed;
    if (Offset != NULL)
        *Offset = Start;
    return TRUE;
}


static
BOOLEAN
LsapRequestAppend(
    _Inout_ PLSAP_REQUEST Request,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_opt_ PULONG Offset)
{
    ULONG Start;

    if (!LsapRequestReserve(Request, Length, &Start))
        return FALSE;

    if (Data != NULL && Length != 0)
        RtlCopyMemory(Request->Data + Start, Data, Length);
    if (Offset != NULL)
        *Offset = Start;
    return TRUE;
}


static
VOID
LsapRequestFree(
    _Inout_ PLSAP_REQUEST Request)
{
    if (Request->Data != NULL)
    {
        SecureZeroMemory(Request->Data, Request->Capacity);
        HeapFree(GetProcessHeap(), 0, Request->Data);
    }

    RtlZeroMemory(Request, sizeof(*Request));
}


static
VOID
LsapFreeReply(
    _In_opt_ PVOID Reply,
    _In_ ULONG Length)
{
    SIZE_T Size = 0;

    if (Reply == NULL)
        return;

    SecureZeroMemory(Reply, Length);
    NtFreeVirtualMemory(NtCurrentProcess(), &Reply, &Size, MEM_RELEASE);
}


static
BOOLEAN
LsapReplyRange(
    _In_ ULONG ReplyLength,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    return Offset <= ReplyLength && Length <= ReplyLength - Offset;
}


/* Sends one call to the package manager and waits for the answer */
static
NTSTATUS
LsapCallLsa(
    _In_ ULONG Function,
    _In_opt_ PLSAP_REQUEST Request,
    _Out_ PVOID *Reply,
    _Out_ PULONG ReplyLength)
{
    LSA_API_MSG Message;
    NTSTATUS Status;

    *Reply = NULL;
    *ReplyLength = 0;

    if (LsapDirectCall != NULL)
    {
        return LsapDirectCall(Function,
                              Request ? Request->Data : NULL,
                              Request ? Request->Length : 0,
                              Reply,
                              ReplyLength);
    }

    if (LsapSspiPort == NULL)
        return STATUS_INVALID_HANDLE;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.ApiNumber = LSASS_REQUEST_SSPI_CALL;
    Message.h.u1.s1.DataLength = LSA_PORT_DATA_SIZE(Message.SspiCall);
    Message.h.u1.s1.TotalLength = LSA_PORT_MESSAGE_SIZE;
    Message.SspiCall.Request.Function = Function;
    Message.SspiCall.Request.RequestLength = Request ? Request->Length : 0;
    Message.SspiCall.Request.RequestBuffer = Request ? Request->Data : NULL;

    Status = NtRequestWaitReplyPort(LsapSspiPort, (PPORT_MESSAGE)&Message, (PPORT_MESSAGE)&Message);
    if (!NT_SUCCESS(Status))
        return Status;

    *Reply = Message.SspiCall.Reply.ReplyBuffer;
    *ReplyLength = Message.SspiCall.Reply.ReplyLength;
    return Message.Status;
}


/* Connects only once LSA is up; early processes keep the built-in providers */
static
NTSTATUS
LsapConnectSspiPort(VOID)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    LSA_CONNECTION_INFO ConnectInfo;
    ULONG ConnectInfoLength = sizeof(ConnectInfo);
    LARGE_INTEGER Timeout;
    HANDLE Event;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, L"\\SECURITY\\LSA_AUTHENTICATION_INITIALIZED");
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenEvent(&Event, SYNCHRONIZE, &Attributes);
    if (!NT_SUCCESS(Status))
        return Status;

    Timeout.QuadPart = 0;
    Status = NtWaitForSingleObject(Event, FALSE, &Timeout);
    NtClose(Event);
    if (Status != STATUS_WAIT_0)
        return STATUS_INVALID_SERVER_STATE;

    RtlInitUnicodeString(&Name, L"\\LsaAuthenticationPort");

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityIdentification;
    Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Qos.EffectiveOnly = TRUE;

    RtlZeroMemory(&ConnectInfo, sizeof(ConnectInfo));
    ConnectInfo.CreateContext = TRUE;
    ConnectInfo.TrustedCaller = NO;

    Status = NtConnectPort(&LsapSspiPort, &Name, &Qos, NULL, NULL, NULL, &ConnectInfo, &ConnectInfoLength);
    if (!NT_SUCCESS(Status))
    {
        LsapSspiPort = NULL;
        return Status;
    }

    if (!NT_SUCCESS(ConnectInfo.Status))
    {
        NtClose(LsapSspiPort);
        LsapSspiPort = NULL;
        return ConnectInfo.Status;
    }

    return STATUS_SUCCESS;
}


static
PWSTR
LsapReplyString(
    _In_reads_bytes_(ReplyLength) PUCHAR Reply,
    _In_ ULONG ReplyLength,
    _In_ ULONG Offset)
{
    PWSTR Start;
    PWSTR Copy;
    SIZE_T Count = 0;
    SIZE_T Limit;

    if (Offset == 0 || Offset >= ReplyLength)
        return NULL;

    Start = (PWSTR)(Reply + Offset);
    Limit = (ReplyLength - Offset) / sizeof(WCHAR);
    while (Count < Limit && Start[Count] != UNICODE_NULL)
        Count++;
    if (Count == Limit)
        return NULL;

    Copy = HeapAlloc(GetProcessHeap(), 0, (Count + 1) * sizeof(WCHAR));
    if (Copy != NULL)
    {
        RtlCopyMemory(Copy, Start, Count * sizeof(WCHAR));
        Copy[Count] = UNICODE_NULL;
    }
    return Copy;
}


static
PLSAP_CLIENT_PACKAGE
LsapFindPackageById(
    _In_ ULONG PackageId)
{
    ULONG Index;

    for (Index = 0; Index < LsapPackageCount; Index++)
    {
        if (LsapPackages[Index].PackageId == PackageId)
            return &LsapPackages[Index];
    }

    return NULL;
}


static
PLSAP_CLIENT_PACKAGE
LsapFindPackageByName(
    _In_opt_ PCWSTR Name)
{
    ULONG Index;

    if (Name == NULL)
        return NULL;

    for (Index = 0; Index < LsapPackageCount; Index++)
    {
        if (LsapPackages[Index].Info.Name != NULL && !lstrcmpiW(LsapPackages[Index].Info.Name, Name))
            return &LsapPackages[Index];
    }

    return NULL;
}


/* Loads the user mode half of a package the first time a context maps */
static
PSECPKG_USER_FUNCTION_TABLE
LsapGetUserTable(
    _In_ PLSAP_CLIENT_PACKAGE Package)
{
    SpUserModeInitializeFn UserModeInitialize;
    PSECPKG_USER_FUNCTION_TABLE Tables = NULL;
    ULONG TableCount = 0;
    ULONG Version = 0;
    PVOID UserFunctions = NULL;
    NTSTATUS Status;

    RtlEnterCriticalSection(&LsapUserLock);

    if (Package->UserTried)
        goto Quit;
    Package->UserTried = TRUE;

    if (Package->DllName == NULL)
        goto Quit;

    Package->UserModule = LoadLibraryW(Package->DllName);
    if (Package->UserModule == NULL)
    {
        WARN("Cannot load %s\n", debugstr_w(Package->DllName));
        goto Quit;
    }

    UserModeInitialize = (SpUserModeInitializeFn)GetProcAddress(Package->UserModule, SECPKG_USERMODEINIT_NAME);
    if (UserModeInitialize == NULL)
        goto Quit;

    Status = UserModeInitialize(SECPKG_INTERFACE_VERSION, &Version, &Tables, &TableCount);
    if (!NT_SUCCESS(Status) || Tables == NULL || TableCount == 0)
        goto Quit;

    if (Tables[0].InstanceInit != NULL)
    {
        Status = Tables[0].InstanceInit(SECPKG_INTERFACE_VERSION, &LsapDllFunctions, &UserFunctions);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Package->UserTable = &Tables[0];

Quit:
    RtlLeaveCriticalSection(&LsapUserLock);
    return Package->UserTable;
}


static
PLSAP_CLIENT_CONTEXT
LsapContextFromHandle(
    _In_opt_ PCtxtHandle Handle)
{
    if (Handle == NULL || Handle->dwUpper != LSAP_HANDLE_TAG || Handle->dwLower == 0)
        return NULL;

    return (PLSAP_CLIENT_CONTEXT)Handle->dwLower;
}


static
PLSAP_CLIENT_CREDENTIAL
LsapCredentialFromHandle(
    _In_opt_ PCredHandle Handle)
{
    if (Handle == NULL || Handle->dwUpper != LSAP_HANDLE_TAG || Handle->dwLower == 0)
        return NULL;

    return (PLSAP_CLIENT_CREDENTIAL)Handle->dwLower;
}


static
PSECPKG_USER_FUNCTION_TABLE
LsapMappedTable(
    _In_ PLSAP_CLIENT_CONTEXT Context)
{
    if (!Context->Mapped)
        return NULL;

    return LsapGetUserTable(Context->Package);
}


/* SSPI ENTRY POINTS ********************************************************/

static
SECURITY_STATUS
SEC_ENTRY
LsapAcquireCredentialsHandleW(
    _In_opt_ SEC_WCHAR *Principal,
    _In_ SEC_WCHAR *PackageName,
    _In_ ULONG CredentialUse,
    _In_opt_ PVOID LogonId,
    _In_opt_ PVOID AuthData,
    _In_opt_ SEC_GET_KEY_FN GetKeyFn,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PCredHandle Credential,
    _Out_opt_ PTimeStamp Expiry)
{
    LSAP_REQUEST Request = {NULL, 0, 0};
    LSA_SSPI_ACQUIRE_REQUEST In;
    LSA_SSPI_ACQUIRE_REPLY Out;
    PLSAP_CLIENT_PACKAGE Package;
    PLSAP_CLIENT_CREDENTIAL Object;
    PVOID Reply = NULL;
    ULONG ReplyLength = 0;
    ULONG PrincipalLength;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(GetKeyFn);
    UNREFERENCED_PARAMETER(GetKeyArgument);

    Package = LsapFindPackageByName(PackageName);
    if (Package == NULL)
        return SEC_E_SECPKG_NOT_FOUND;

    PrincipalLength = Principal ? lstrlenW(Principal) * sizeof(WCHAR) : 0;

    RtlZeroMemory(&In, sizeof(In));
    In.PackageId = Package->PackageId;
    In.CredentialUse = CredentialUse;
    if (LogonId != NULL)
        In.LogonId = *(PLUID)LogonId;
    In.AuthData = (ULONG64)(ULONG_PTR)AuthData;
    In.PrincipalLength = PrincipalLength;

    if (!LsapRequestAppend(&Request, &In, sizeof(In), NULL) ||
        !LsapRequestAppend(&Request, Principal, PrincipalLength, &In.PrincipalOffset))
    {
        LsapRequestFree(&Request);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    if (PrincipalLength == 0)
        In.PrincipalOffset = 0;
    RtlCopyMemory(Request.Data, &In, sizeof(In));

    Status = LsapCallLsa(LsaSspiAcquireCredentials, &Request, &Reply, &ReplyLength);
    LsapRequestFree(&Request);

    if (NT_SUCCESS(Status) && (Reply == NULL || ReplyLength < sizeof(Out)))
        Status = STATUS_INTERNAL_ERROR;
    if (!NT_SUCCESS(Status))
    {
        LsapFreeReply(Reply, ReplyLength);
        return LsapMapStatus(Status);
    }

    RtlCopyMemory(&Out, Reply, sizeof(Out));
    LsapFreeReply(Reply, ReplyLength);

    Object = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Object));
    if (Object == NULL)
    {
        LSA_SSPI_HANDLE_REQUEST Close;
        LSAP_REQUEST CloseRequest = {NULL, 0, 0};

        RtlZeroMemory(&Close, sizeof(Close));
        Close.Handle = Out.CredentialHandle;
        if (LsapRequestAppend(&CloseRequest, &Close, sizeof(Close), NULL) &&
            NT_SUCCESS(LsapCallLsa(LsaSspiFreeCredentials, &CloseRequest, &Reply, &ReplyLength)))
        {
            LsapFreeReply(Reply, ReplyLength);
        }
        LsapRequestFree(&CloseRequest);
        return SEC_E_INSUFFICIENT_MEMORY;
    }

    Object->Handle = Out.CredentialHandle;
    Object->Package = Package;
    Credential->dwLower = (ULONG_PTR)Object;
    Credential->dwUpper = LSAP_HANDLE_TAG;
    if (Expiry != NULL)
        RtlCopyMemory(Expiry, &Out.Expiry, sizeof(*Expiry));

    return SEC_E_OK;
}


static
NTSTATUS
LsapCloseLsaHandle(
    _In_ ULONG Function,
    _In_ ULONG64 Handle)
{
    LSAP_REQUEST Request = {NULL, 0, 0};
    LSA_SSPI_HANDLE_REQUEST In;
    PVOID Reply = NULL;
    ULONG ReplyLength = 0;
    NTSTATUS Status;

    RtlZeroMemory(&In, sizeof(In));
    In.Handle = Handle;
    if (!LsapRequestAppend(&Request, &In, sizeof(In), NULL))
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = LsapCallLsa(Function, &Request, &Reply, &ReplyLength);
    LsapFreeReply(Reply, ReplyLength);
    LsapRequestFree(&Request);
    return Status;
}


static
SECURITY_STATUS
SEC_ENTRY
LsapFreeCredentialsHandle(
    _In_ PCredHandle Credential)
{
    PLSAP_CLIENT_CREDENTIAL Object = LsapCredentialFromHandle(Credential);
    NTSTATUS Status;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = LsapCloseLsaHandle(LsaSspiFreeCredentials, Object->Handle);
    HeapFree(GetProcessHeap(), 0, Object);
    return LsapMapStatus(Status);
}


/* Builds the request, runs Init or Accept in LSA and unpacks the reply */
static
SECURITY_STATUS
LsapProcessContext(
    _In_ BOOLEAN Accept,
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ SEC_WCHAR *TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc Input,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_opt_ PULONG ContextAttributes,
    _Out_opt_ PTimeStamp Expiry)
{
    LSAP_REQUEST Request = {NULL, 0, 0};
    LSA_SSPI_CONTEXT_REQUEST In;
    LSA_SSPI_CONTEXT_REPLY Out;
    LSA_SSPI_BUFFER Wire;
    PLSAP_CLIENT_CREDENTIAL CredentialObject = LsapCredentialFromHandle(Credential);
    PLSAP_CLIENT_CONTEXT ContextObject = LsapContextFromHandle(Context);
    PLSAP_CLIENT_PACKAGE Package;
    PSECPKG_USER_FUNCTION_TABLE UserTable;
    BOOLEAN Allocate = (ContextRequirements & ISC_REQ_ALLOCATE_MEMORY) != 0;
    PUCHAR Reply = NULL;
    ULONG ReplyLength = 0;
    ULONG TargetLength;
    ULONG Index;
    SecBuffer Packed;
    BOOLEAN KeepOutput = FALSE;
    NTSTATUS CallStatus;
    NTSTATUS Status = STATUS_SUCCESS;

    if (CredentialObject == NULL && ContextObject == NULL)
        return SEC_E_INVALID_HANDLE;

    if ((Input != NULL && Input->cBuffers > LSAP_MAX_BUFFERS) ||
        (Output != NULL && Output->cBuffers > LSAP_MAX_BUFFERS))
    {
        return SEC_E_INVALID_TOKEN;
    }

    Package = ContextObject ? ContextObject->Package : CredentialObject->Package;
    TargetLength = TargetName ? lstrlenW(TargetName) * sizeof(WCHAR) : 0;

    RtlZeroMemory(&In, sizeof(In));
    In.PackageId = Package->PackageId;
    In.ContextRequirements = ContextRequirements;
    In.CredentialHandle = CredentialObject ? CredentialObject->Handle : 0;
    In.ContextHandle = ContextObject ? ContextObject->Handle : 0;
    In.TargetDataRep = TargetDataRep;
    In.TargetLength = TargetLength;
    In.InputCount = Input ? Input->cBuffers : 0;
    In.OutputCount = Output ? Output->cBuffers : 0;

    if (!LsapRequestAppend(&Request, &In, sizeof(In), NULL) ||
        (TargetLength != 0 && !LsapRequestAppend(&Request, TargetName, TargetLength, &In.TargetOffset)) ||
        !LsapRequestReserve(&Request, In.InputCount * sizeof(Wire), &In.InputOffset) ||
        !LsapRequestReserve(&Request, In.OutputCount * sizeof(Wire), &In.OutputOffset))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    for (Index = 0; Index < In.InputCount; Index++)
    {
        PSecBuffer Buffer = &Input->pBuffers[Index];

        Wire.BufferType = Buffer->BufferType;
        Wire.Length = (Buffer->pvBuffer != NULL) ? Buffer->cbBuffer : 0;
        Wire.MaximumLength = Wire.Length;
        Wire.Offset = 0;
        if (Wire.Length != 0 && !LsapRequestAppend(&Request, Buffer->pvBuffer, Wire.Length, &Wire.Offset))
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }
        RtlCopyMemory(Request.Data + In.InputOffset + Index * sizeof(Wire), &Wire, sizeof(Wire));
    }

    for (Index = 0; Index < In.OutputCount; Index++)
    {
        PSecBuffer Buffer = &Output->pBuffers[Index];

        Wire.BufferType = Buffer->BufferType;
        Wire.Length = 0;
        Wire.Offset = 0;
        Wire.MaximumLength = Allocate ? 0 : Buffer->cbBuffer;
        RtlCopyMemory(Request.Data + In.OutputOffset + Index * sizeof(Wire), &Wire, sizeof(Wire));
    }

    RtlCopyMemory(Request.Data, &In, sizeof(In));

    CallStatus = LsapCallLsa(Accept ? LsaSspiAcceptContext : LsaSspiInitializeContext,
                             &Request,
                             (PVOID*)&Reply,
                             &ReplyLength);

    /* A failed call may still carry an error token for the peer */
    if (Reply == NULL || ReplyLength < sizeof(Out))
    {
        Status = NT_SUCCESS(CallStatus) ? STATUS_INTERNAL_ERROR : CallStatus;
        goto Quit;
    }
    RtlCopyMemory(&Out, Reply, sizeof(Out));

    /* Only allocated tokens can be told apart from untouched caller buffers */
    if (!NT_SUCCESS(CallStatus) && !Allocate)
    {
        Status = CallStatus;
        goto Quit;
    }

    if (Out.OutputCount != In.OutputCount ||
        !LsapReplyRange(ReplyLength, Out.OutputOffset, Out.OutputCount * sizeof(Wire)) ||
        (Out.MappedContext && !LsapReplyRange(ReplyLength, Out.ContextDataOffset, Out.ContextDataLength)))
    {
        Status = STATUS_INTERNAL_ERROR;
        goto Quit;
    }

    /* Copy the tokens out before anything else can fail */
    for (Index = 0; Index < Out.OutputCount; Index++)
    {
        PSecBuffer Buffer = &Output->pBuffers[Index];

        RtlCopyMemory(&Wire, Reply + Out.OutputOffset + Index * sizeof(Wire), sizeof(Wire));
        if (!LsapReplyRange(ReplyLength, Wire.Offset, Wire.Length))
        {
            Status = STATUS_INTERNAL_ERROR;
            goto Quit;
        }

        if (Allocate)
        {
            Buffer->pvBuffer = NULL;
            if (Wire.Length != 0)
            {
                Buffer->pvBuffer = HeapAlloc(GetProcessHeap(), 0, Wire.Length);
                if (Buffer->pvBuffer == NULL)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    goto Quit;
                }
                RtlCopyMemory(Buffer->pvBuffer, Reply + Wire.Offset, Wire.Length);
            }
        }
        else if (Wire.Length != 0)
        {
            if (Buffer->pvBuffer == NULL || Wire.Length > Buffer->cbBuffer)
            {
                Status = SEC_E_BUFFER_TOO_SMALL;
                goto Quit;
            }
            RtlCopyMemory(Buffer->pvBuffer, Reply + Wire.Offset, Wire.Length);
        }
        Buffer->cbBuffer = Wire.Length;
    }

    if (!NT_SUCCESS(CallStatus))
    {
        Status = CallStatus;
        KeepOutput = TRUE;
        if (ContextAttributes != NULL)
        {
            *ContextAttributes = Out.ContextAttributes;
            if (Allocate)
                *ContextAttributes |= ISC_RET_ALLOCATED_MEMORY;
        }
        goto Quit;
    }

    if (ContextObject == NULL && Out.ContextHandle != 0)
    {
        ContextObject = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ContextObject));
        if (ContextObject == NULL)
        {
            LsapCloseLsaHandle(LsaSspiDeleteContext, Out.ContextHandle);
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }
        ContextObject->Handle = Out.ContextHandle;
    }

    if (ContextObject != NULL)
    {
        /* Negotiate hands the context to the mechanism it picked */
        PLSAP_CLIENT_PACKAGE Current = LsapFindPackageById(Out.PackageId);

        if (Current != NULL)
            ContextObject->Package = Current;
        else if (ContextObject->Package == NULL)
            ContextObject->Package = Package;

        if (NewContext != NULL)
        {
            NewContext->dwLower = (ULONG_PTR)ContextObject;
            NewContext->dwUpper = LSAP_HANDLE_TAG;
        }
    }

    if (Out.MappedContext && ContextObject != NULL)
    {
        UserTable = LsapGetUserTable(ContextObject->Package);
        if (UserTable == NULL || UserTable->InitUserModeContext == NULL)
        {
            ERR("No user mode half for %s\n", debugstr_w(ContextObject->Package->Info.Name));
            Status = SEC_E_UNSUPPORTED_FUNCTION;
            goto Quit;
        }

        /* The package frees the packed context through FreeHeap */
        Packed.BufferType = SECBUFFER_TOKEN;
        Packed.cbBuffer = Out.ContextDataLength;
        Packed.pvBuffer = LsapClientAllocateHeap(max(Out.ContextDataLength, 1));
        if (Packed.pvBuffer == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }
        RtlCopyMemory(Packed.pvBuffer, Reply + Out.ContextDataOffset, Out.ContextDataLength);

        Status = UserTable->InitUserModeContext((LSA_SEC_HANDLE)ContextObject->Handle, &Packed);
        if (!NT_SUCCESS(Status))
            goto Quit;

        ContextObject->Mapped = TRUE;
    }

    if (ContextAttributes != NULL)
    {
        *ContextAttributes = Out.ContextAttributes;
        if (Allocate)
            *ContextAttributes |= ISC_RET_ALLOCATED_MEMORY;
    }
    if (Expiry != NULL)
        RtlCopyMemory(Expiry, &Out.Expiry, sizeof(*Expiry));

    /* Continue and complete codes from the package go back as they are */
    Status = CallStatus;

Quit:
    if (!NT_SUCCESS(Status) && !KeepOutput && Allocate && Output != NULL && Reply != NULL)
    {
        for (Index = 0; Index < Output->cBuffers; Index++)
        {
            if (Output->pBuffers[Index].pvBuffer != NULL)
            {
                HeapFree(GetProcessHeap(), 0, Output->pBuffers[Index].pvBuffer);
                Output->pBuffers[Index].pvBuffer = NULL;
                Output->pBuffers[Index].cbBuffer = 0;
            }
        }
    }

    LsapFreeReply(Reply, ReplyLength);
    LsapRequestFree(&Request);
    return LsapMapStatus(Status);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapInitializeSecurityContextW(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ SEC_WCHAR *TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttributes,
    _Out_opt_ PTimeStamp Expiry)
{
    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(Reserved2);

    return LsapProcessContext(FALSE,
                              Credential,
                              Context,
                              TargetName,
                              ContextRequirements,
                              TargetDataRep,
                              Input,
                              NewContext,
                              Output,
                              ContextAttributes,
                              Expiry);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapAcceptSecurityContext(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttributes,
    _Out_opt_ PTimeStamp Expiry)
{
    return LsapProcessContext(TRUE,
                              Credential,
                              Context,
                              NULL,
                              ContextRequirements,
                              TargetDataRep,
                              Input,
                              NewContext,
                              Output,
                              ContextAttributes,
                              Expiry);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapDeleteSecurityContext(
    _In_ PCtxtHandle Context)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;
    NTSTATUS Status;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table != NULL && Table->DeleteUserModeContext != NULL)
        Table->DeleteUserModeContext((LSA_SEC_HANDLE)Object->Handle);

    Status = LsapCloseLsaHandle(LsaSspiDeleteContext, Object->Handle);
    HeapFree(GetProcessHeap(), 0, Object);
    return LsapMapStatus(Status);
}


/* Size of the attribute structures LSA can answer before a context maps */
static
ULONG
LsapFixedAttributeSize(
    _In_ ULONG Attribute)
{
    switch (Attribute)
    {
        case SECPKG_ATTR_SIZES:
            return sizeof(SecPkgContext_Sizes);
        case SECPKG_ATTR_FLAGS:
            return sizeof(SecPkgContext_Flags);
        case SECPKG_ATTR_LIFESPAN:
            return sizeof(SecPkgContext_Lifespan);
        case SECPKG_ATTR_STREAM_SIZES:
            return sizeof(SecPkgContext_StreamSizes);
    }

    return 0;
}


static
SECURITY_STATUS
LsapQueryLsaAttribute(
    _In_ ULONG Function,
    _In_ ULONG64 Handle,
    _In_ ULONG Attribute,
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    LSAP_REQUEST Request = {NULL, 0, 0};
    LSA_SSPI_HANDLE_REQUEST In;
    LSA_SSPI_QUERY_REPLY Out;
    PUCHAR Reply = NULL;
    ULONG ReplyLength = 0;
    NTSTATUS Status;

    RtlZeroMemory(&In, sizeof(In));
    In.Handle = Handle;
    In.Attribute = Attribute;
    if (!LsapRequestAppend(&Request, &In, sizeof(In), NULL))
        return SEC_E_INSUFFICIENT_MEMORY;

    Status = LsapCallLsa(Function, &Request, (PVOID*)&Reply, &ReplyLength);
    LsapRequestFree(&Request);

    if (NT_SUCCESS(Status))
    {
        if (Reply == NULL || ReplyLength < sizeof(Out))
        {
            Status = STATUS_INTERNAL_ERROR;
        }
        else
        {
            RtlCopyMemory(&Out, Reply, sizeof(Out));
            if (Out.Length < Size || !LsapReplyRange(ReplyLength, Out.Offset, Size))
                Status = STATUS_INTERNAL_ERROR;
            else
                RtlCopyMemory(Buffer, Reply + Out.Offset, Size);
        }
    }

    LsapFreeReply(Reply, ReplyLength);
    return LsapMapStatus(Status);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapQueryContextAttributesW(
    _In_ PCtxtHandle Context,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;
    ULONG Size;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table != NULL && Table->SpQueryContextAttributes != NULL)
        return LsapMapStatus(Table->SpQueryContextAttributes((LSA_SEC_HANDLE)Object->Handle, Attribute, Buffer));

    Size = LsapFixedAttributeSize(Attribute);
    if (Size == 0)
        return SEC_E_UNSUPPORTED_FUNCTION;

    return LsapQueryLsaAttribute(LsaSspiQueryContextAttributes, Object->Handle, Attribute, Buffer, Size);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapQueryCredentialsAttributesW(
    _In_ PCredHandle Credential,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    UNREFERENCED_PARAMETER(Credential);
    UNREFERENCED_PARAMETER(Attribute);
    UNREFERENCED_PARAMETER(Buffer);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


static
SECURITY_STATUS
LsapGetContextToken(
    _In_ PCtxtHandle Context,
    _Out_ PHANDLE Token)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;

    *Token = NULL;
    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table == NULL || Table->GetContextToken == NULL)
        return SEC_E_NO_IMPERSONATION;

    return LsapMapStatus(Table->GetContextToken((LSA_SEC_HANDLE)Object->Handle, Token));
}


static
SECURITY_STATUS
SEC_ENTRY
LsapQuerySecurityContextToken(
    _In_ PCtxtHandle Context,
    _Out_ PVOID *Token)
{
    HANDLE ContextToken;
    SECURITY_STATUS Status;

    *Token = NULL;
    Status = LsapGetContextToken(Context, &ContextToken);
    if (Status != SEC_E_OK)
        return Status;

    /* The caller owns and closes what it gets back */
    if (!DuplicateHandle(GetCurrentProcess(), ContextToken, GetCurrentProcess(), (PHANDLE)Token,
                         0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        return SEC_E_INTERNAL_ERROR;
    }

    return SEC_E_OK;
}


static
SECURITY_STATUS
SEC_ENTRY
LsapImpersonateSecurityContext(
    _In_ PCtxtHandle Context)
{
    HANDLE Token;
    SECURITY_STATUS Status;

    Status = LsapGetContextToken(Context, &Token);
    if (Status != SEC_E_OK)
        return Status;

    if (!SetThreadToken(NULL, Token))
        return SEC_E_NO_IMPERSONATION;

    return SEC_E_OK;
}


static
SECURITY_STATUS
SEC_ENTRY
LsapRevertSecurityContext(
    _In_ PCtxtHandle Context)
{
    if (LsapContextFromHandle(Context) == NULL)
        return SEC_E_INVALID_HANDLE;

    if (!SetThreadToken(NULL, NULL))
        return SEC_E_INTERNAL_ERROR;

    return SEC_E_OK;
}


static
SECURITY_STATUS
SEC_ENTRY
LsapMakeSignature(
    _In_ PCtxtHandle Context,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table == NULL || Table->MakeSignature == NULL)
        return SEC_E_UNSUPPORTED_FUNCTION;

    return LsapMapStatus(Table->MakeSignature((LSA_SEC_HANDLE)Object->Handle,
                                              QualityOfProtection,
                                              Message,
                                              SequenceNumber));
}


static
SECURITY_STATUS
SEC_ENTRY
LsapVerifySignature(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber,
    _Out_opt_ PULONG QualityOfProtection)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;
    ULONG Qop = 0;
    NTSTATUS Status;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table == NULL || Table->VerifySignature == NULL)
        return SEC_E_UNSUPPORTED_FUNCTION;

    Status = Table->VerifySignature((LSA_SEC_HANDLE)Object->Handle, Message, SequenceNumber, &Qop);
    if (QualityOfProtection != NULL)
        *QualityOfProtection = Qop;
    return LsapMapStatus(Status);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapEncryptMessage(
    _In_ PCtxtHandle Context,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table == NULL || Table->SealMessage == NULL)
        return SEC_E_UNSUPPORTED_FUNCTION;

    return LsapMapStatus(Table->SealMessage((LSA_SEC_HANDLE)Object->Handle,
                                            QualityOfProtection,
                                            Message,
                                            SequenceNumber));
}


static
SECURITY_STATUS
SEC_ENTRY
LsapDecryptMessage(
    _In_ PCtxtHandle Context,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber,
    _Out_opt_ PULONG QualityOfProtection)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;
    ULONG Qop = 0;
    NTSTATUS Status;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table == NULL || Table->UnsealMessage == NULL)
        return SEC_E_UNSUPPORTED_FUNCTION;

    Status = Table->UnsealMessage((LSA_SEC_HANDLE)Object->Handle, Message, SequenceNumber, &Qop);
    if (QualityOfProtection != NULL)
        *QualityOfProtection = Qop;
    return LsapMapStatus(Status);
}


static
SECURITY_STATUS
SEC_ENTRY
LsapCompleteAuthToken(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Token)
{
    PLSAP_CLIENT_CONTEXT Object = LsapContextFromHandle(Context);
    PSECPKG_USER_FUNCTION_TABLE Table;

    if (Object == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = LsapMappedTable(Object);
    if (Table == NULL || Table->CompleteAuthToken == NULL)
        return SEC_E_OK;

    return LsapMapStatus(Table->CompleteAuthToken((LSA_SEC_HANDLE)Object->Handle, Token));
}


static const SecurityFunctionTableW LsapFunctionTableW =
{
    SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION,
    NULL,
    LsapQueryCredentialsAttributesW,
    LsapAcquireCredentialsHandleW,
    LsapFreeCredentialsHandle,
    NULL,
    LsapInitializeSecurityContextW,
    LsapAcceptSecurityContext,
    LsapCompleteAuthToken,
    LsapDeleteSecurityContext,
    NULL,
    LsapQueryContextAttributesW,
    LsapImpersonateSecurityContext,
    LsapRevertSecurityContext,
    LsapMakeSignature,
    LsapVerifySignature,
    FreeContextBuffer,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    LsapQuerySecurityContextToken,
    LsapEncryptMessage,
    LsapDecryptMessage,
    NULL
};


/**
 * @brief Registers the packages LSA hosts ahead of the built-in providers.
 *
 * Returns FALSE when LSA cannot be reached, so the caller keeps its
 * built-in packages.
 */
BOOL
SECUR32_initLsaProvider(VOID)
{
    PLSA_SSPI_ENUM_REPLY Enum;
    PSecPkgInfoW Infos = NULL;
    SecureProvider *Provider;
    HMODULE Lsasrv;
    PUCHAR Reply = NULL;
    ULONG ReplyLength = 0;
    ULONG Count;
    ULONG Index;
    NTSTATUS Status;

    RtlInitializeCriticalSection(&LsapUserLock);
    LsapDllFunctions.AllocateHeap = LsapClientAllocateHeap;
    LsapDllFunctions.FreeHeap = LsapClientFreeHeap;

    /* Inside lsass the package manager is called directly */
    Lsasrv = GetModuleHandleW(L"lsasrv.dll");
    if (Lsasrv != NULL)
        LsapDirectCall = (PLSA_SSPI_DIRECT_CALL)GetProcAddress(Lsasrv, "LsaISspiDirectCall");

    if (LsapDirectCall == NULL)
    {
        Status = LsapConnectSspiPort();
        if (!NT_SUCCESS(Status))
        {
            TRACE("LSA not reachable (0x%08lx)\n", Status);
            return FALSE;
        }
    }

    Status = LsapCallLsa(LsaSspiEnumeratePackages, NULL, (PVOID*)&Reply, &ReplyLength);
    if (!NT_SUCCESS(Status) || Reply == NULL || ReplyLength < sizeof(ULONG))
    {
        WARN("Package enumeration failed (0x%08lx)\n", Status);
        goto Fail;
    }

    Enum = (PLSA_SSPI_ENUM_REPLY)Reply;
    Count = Enum->PackageCount;
    if (Count == 0 || Count > 64 ||
        ReplyLength < FIELD_OFFSET(LSA_SSPI_ENUM_REPLY, Packages[Count]))
    {
        goto Fail;
    }

    LsapPackages = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(*LsapPackages));
    Infos = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(*Infos));
    if (LsapPackages == NULL || Infos == NULL)
        goto Fail;

    for (Index = 0; Index < Count; Index++)
    {
        LSA_SSPI_PACKAGE Wire;
        PLSAP_CLIENT_PACKAGE Package = &LsapPackages[LsapPackageCount];

        RtlCopyMemory(&Wire, &Enum->Packages[Index], sizeof(Wire));
        Package->PackageId = Wire.PackageId;
        Package->Info.fCapabilities = Wire.Capabilities;
        Package->Info.wVersion = Wire.Version;
        Package->Info.wRPCID = Wire.RpcId;
        Package->Info.cbMaxToken = Wire.MaxToken;
        Package->Info.Name = LsapReplyString(Reply, ReplyLength, Wire.NameOffset);
        Package->Info.Comment = LsapReplyString(Reply, ReplyLength, Wire.CommentOffset);
        Package->DllName = LsapReplyString(Reply, ReplyLength, Wire.DllNameOffset);
        if (Package->Info.Name == NULL)
            continue;

        Infos[LsapPackageCount] = Package->Info;
        LsapPackageCount++;
    }

    LsapFreeReply(Reply, ReplyLength);
    Reply = NULL;

    if (LsapPackageCount == 0)
        goto Fail;

    Provider = SECUR32_addProvider(NULL, &LsapFunctionTableW, NULL);
    if (Provider == NULL)
        goto Fail;

    SECUR32_addPackages(Provider, LsapPackageCount, NULL, Infos);
    HeapFree(GetProcessHeap(), 0, Infos);
    return TRUE;

Fail:
    LsapFreeReply(Reply, ReplyLength);
    if (Infos != NULL)
        HeapFree(GetProcessHeap(), 0, Infos);
    LsapPackageCount = 0;
    LsapDirectCall = NULL;
    if (LsapSspiPort != NULL)
    {
        NtClose(LsapSspiPort);
        LsapSspiPort = NULL;
    }
    return FALSE;
}
