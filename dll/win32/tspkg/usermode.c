/*
 * PROJECT:     ReactOS TS Service Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User mode half: hands the delegated credentials and tokens to the caller
 */

#include "tspkg.h"

WINE_DEFAULT_DEBUG_CHANNEL(tspkg);

typedef struct _TSP_USER_CONTEXT
{
    LIST_ENTRY Entry;
    LSA_SEC_HANDLE Handle;
    HANDLE Token;
    HANDLE FullToken;
    HANDLE IdentifyToken;
    ULONG Flags;
    ULONG TrustStatus[2];
    PUCHAR LogonBuffer;
    ULONG LogonBufferLength;
    PSecPkgInfoW PackageInfo;
    ULONG PackageInfoLength;
} TSP_USER_CONTEXT, *PTSP_USER_CONTEXT;

PSECPKG_DLL_FUNCTIONS TspDllFunctions;

static LIST_ENTRY TspUserContexts;
static RTL_CRITICAL_SECTION TspUserLock;
static LONG TspUserReady;


static
VOID
TspInitUserList(VOID)
{
    if (InterlockedCompareExchange(&TspUserReady, 1, 0) == 0)
    {
        InitializeListHead(&TspUserContexts);
        RtlInitializeCriticalSection(&TspUserLock);
        InterlockedExchange(&TspUserReady, 2);
        return;
    }

    while (TspUserReady != 2)
        YieldProcessor();
}


/* Caller holds TspUserLock */
static
PTSP_USER_CONTEXT
TspFindUserContext(
    _In_ LSA_SEC_HANDLE Handle)
{
    PLIST_ENTRY Entry;
    PTSP_USER_CONTEXT Context;

    for (Entry = TspUserContexts.Flink; Entry != &TspUserContexts; Entry = Entry->Flink)
    {
        Context = CONTAINING_RECORD(Entry, TSP_USER_CONTEXT, Entry);
        if (Context->Handle == Handle)
            return Context;
    }

    return NULL;
}


static
VOID
TspWipeLogonBuffer(
    _Inout_ PTSP_USER_CONTEXT Context)
{
    if (Context->LogonBuffer == NULL)
        return;

    RtlSecureZeroMemory(Context->LogonBuffer, Context->LogonBufferLength);
    TspFree(Context->LogonBuffer);
    Context->LogonBuffer = NULL;
    Context->LogonBufferLength = 0;
}


static
VOID
TspFreeUserContext(
    _In_ PTSP_USER_CONTEXT Context)
{
    if (Context->Token != NULL)
        NtClose(Context->Token);
    if (Context->FullToken != NULL)
        NtClose(Context->FullToken);
    if (Context->IdentifyToken != NULL)
        NtClose(Context->IdentifyToken);

    TspWipeLogonBuffer(Context);
    TspFree(Context->PackageInfo);
    TspFree(Context);
}


static
BOOLEAN
TspPackedRange(
    _In_ PSecBuffer Buffer,
    _In_ PTSP_PACKED_STRING String)
{
    return String->Offset <= Buffer->cbBuffer &&
           String->Length <= Buffer->cbBuffer - String->Offset &&
           String->Length <= UNICODE_STRING_MAX_BYTES - sizeof(WCHAR);
}


/* Same layout an interactive logon submits, strings placed after the header */
static
NTSTATUS
TspBuildLogonBuffer(
    _In_ PSecBuffer Packed,
    _In_ PTSP_PACKED_CONTEXT Header,
    _Inout_ PTSP_USER_CONTEXT Context)
{
    PTSP_KERB_UNLOCK_LOGON Logon;
    PUCHAR Base = Packed->pvBuffer;
    PUCHAR Cursor;
    ULONG Size;

    Size = sizeof(*Logon) + Header->DomainName.Length + Header->UserName.Length +
           Header->Password.Length + 3 * sizeof(WCHAR);

    Logon = TspAlloc(Size);
    if (Logon == NULL)
        return STATUS_NO_MEMORY;

    Logon->Logon.MessageType = (Context->Flags & TSP_FLAG_LOOPBACK) ?
                               (KERB_LOGON_SUBMIT_TYPE)TSP_KERB_NO_ELEVATION_LOGON :
                               KerbInteractiveLogon;
    Cursor = (PUCHAR)(Logon + 1);

    Logon->Logon.LogonDomainName.Length = (USHORT)Header->DomainName.Length;
    Logon->Logon.LogonDomainName.MaximumLength = (USHORT)(Header->DomainName.Length + sizeof(WCHAR));
    Logon->Logon.LogonDomainName.Buffer = (PWSTR)(Cursor - (PUCHAR)Logon);
    RtlCopyMemory(Cursor, Base + Header->DomainName.Offset, Header->DomainName.Length);
    Cursor += Logon->Logon.LogonDomainName.MaximumLength;

    Logon->Logon.UserName.Length = (USHORT)Header->UserName.Length;
    Logon->Logon.UserName.MaximumLength = (USHORT)(Header->UserName.Length + sizeof(WCHAR));
    Logon->Logon.UserName.Buffer = (PWSTR)(Cursor - (PUCHAR)Logon);
    RtlCopyMemory(Cursor, Base + Header->UserName.Offset, Header->UserName.Length);
    Cursor += Logon->Logon.UserName.MaximumLength;

    Logon->Logon.Password.Length = (USHORT)Header->Password.Length;
    Logon->Logon.Password.MaximumLength = (USHORT)(Header->Password.Length + sizeof(WCHAR));
    Logon->Logon.Password.Buffer = (PWSTR)(Cursor - (PUCHAR)Logon);
    RtlCopyMemory(Cursor, Base + Header->Password.Offset, Header->Password.Length);

    Context->LogonBuffer = (PUCHAR)Logon;
    Context->LogonBufferLength = Size;
    return STATUS_SUCCESS;
}


static
NTSTATUS
TspCopyPackageInfo(
    _In_ PSecBuffer Packed,
    _In_ PTSP_PACKED_CONTEXT Header,
    _Inout_ PTSP_USER_CONTEXT Context)
{
    PUCHAR Base = Packed->pvBuffer;
    PSecPkgInfoW Info;
    PUCHAR Cursor;
    ULONG Size;

    Size = sizeof(*Info) + Header->PackageName.Length + Header->PackageComment.Length;

    Info = TspAlloc(Size);
    if (Info == NULL)
        return STATUS_NO_MEMORY;

    Info->fCapabilities = Header->PackageCapabilities;
    Info->wVersion = Header->PackageVersion;
    Info->wRPCID = Header->PackageRpcId;
    Info->cbMaxToken = Header->PackageMaxToken;

    /* Packed names include their terminator */
    Cursor = (PUCHAR)(Info + 1);
    if (Header->PackageName.Length >= sizeof(WCHAR))
    {
        RtlCopyMemory(Cursor, Base + Header->PackageName.Offset, Header->PackageName.Length);
        Info->Name = (SEC_WCHAR*)Cursor;
        Cursor += Header->PackageName.Length;
    }
    if (Header->PackageComment.Length >= sizeof(WCHAR))
    {
        RtlCopyMemory(Cursor, Base + Header->PackageComment.Offset, Header->PackageComment.Length);
        Info->Comment = (SEC_WCHAR*)Cursor;
    }

    Context->PackageInfo = Info;
    Context->PackageInfoLength = Size;
    return STATUS_SUCCESS;
}


/* USER MODE ENTRY POINTS **************************************************/

static
NTSTATUS
NTAPI
TspInstanceInit(
    _In_ ULONG Version,
    _In_ PSECPKG_DLL_FUNCTIONS FunctionTable,
    _Out_ PVOID *UserFunctions)
{
    UNREFERENCED_PARAMETER(Version);

    TspDllFunctions = FunctionTable;
    *UserFunctions = &TspUserFunctionTable;
    TspInitUserList();
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
TspInitUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBuffer PackedContext)
{
    PTSP_PACKED_CONTEXT Header = PackedContext->pvBuffer;
    PTSP_USER_CONTEXT Context;
    PTSP_USER_CONTEXT Old;
    NTSTATUS Status;

    TspInitUserList();

    if (Header == NULL || PackedContext->cbBuffer < sizeof(*Header))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (!TspPackedRange(PackedContext, &Header->UserName) ||
        !TspPackedRange(PackedContext, &Header->DomainName) ||
        !TspPackedRange(PackedContext, &Header->Password) ||
        !TspPackedRange(PackedContext, &Header->PackageName) ||
        !TspPackedRange(PackedContext, &Header->PackageComment))
    {
        Status = STATUS_INTERNAL_ERROR;
        goto Quit;
    }

    Context = TspAlloc(sizeof(*Context));
    if (Context == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    Context->Handle = ContextHandle;
    Context->Token = (HANDLE)(ULONG_PTR)Header->Token;
    Context->FullToken = (HANDLE)(ULONG_PTR)Header->FullToken;
    Context->IdentifyToken = (HANDLE)(ULONG_PTR)Header->IdentifyToken;
    Context->Flags = Header->Flags;
    Context->TrustStatus[0] = Header->TrustErrorStatus;
    Context->TrustStatus[1] = Header->TrustInfoStatus;

    Status = TspCopyPackageInfo(PackedContext, Header, Context);
    if (NT_SUCCESS(Status) && Header->HasCredentials)
        Status = TspBuildLogonBuffer(PackedContext, Header, Context);

    if (!NT_SUCCESS(Status))
    {
        TspFreeUserContext(Context);
        goto Quit;
    }

    RtlEnterCriticalSection(&TspUserLock);
    Old = TspFindUserContext(ContextHandle);
    if (Old != NULL)
        RemoveEntryList(&Old->Entry);
    InsertTailList(&TspUserContexts, &Context->Entry);
    RtlLeaveCriticalSection(&TspUserLock);

    if (Old != NULL)
        TspFreeUserContext(Old);

Quit:
    if (PackedContext->pvBuffer != NULL)
    {
        RtlSecureZeroMemory(PackedContext->pvBuffer, PackedContext->cbBuffer);
        FreeContextBuffer(PackedContext->pvBuffer);
        PackedContext->pvBuffer = NULL;
    }

    return Status;
}


static
NTSTATUS
NTAPI
TspGetContextToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Out_ PHANDLE ImpersonationToken)
{
    PTSP_USER_CONTEXT Context;
    NTSTATUS Status = SEC_E_NO_IMPERSONATION;

    RtlEnterCriticalSection(&TspUserLock);
    Context = TspFindUserContext(ContextHandle);
    if (Context != NULL && Context->Token != NULL)
    {
        *ImpersonationToken = Context->Token;
        Status = STATUS_SUCCESS;
    }
    RtlLeaveCriticalSection(&TspUserLock);

    return Status;
}


/* Hands out the delegated logon data once, then wipes it */
static
NTSTATUS
TspQueryClientCreds(
    _Inout_ PTSP_USER_CONTEXT Context,
    _Out_ PSecPkgContext_ClientCreds Creds)
{
    RtlZeroMemory(Creds, sizeof(*Creds));

    if (Context->LogonBuffer == NULL || Context->LogonBufferLength == 0)
        return SEC_E_NO_CREDENTIALS;

    Creds->AuthBuffer = TspAlloc(Context->LogonBufferLength);
    if (Creds->AuthBuffer == NULL)
        return STATUS_NO_MEMORY;

    RtlCopyMemory(Creds->AuthBuffer, Context->LogonBuffer, Context->LogonBufferLength);
    Creds->AuthBufferLen = Context->LogonBufferLength;

    TspWipeLogonBuffer(Context);
    return STATUS_SUCCESS;
}


static
NTSTATUS
TspQueryPackageInfo(
    _In_ PTSP_USER_CONTEXT Context,
    _Out_ PSecPkgContext_PackageInfoW Info)
{
    PSecPkgInfoW Copy;
    LONG_PTR Shift;

    Info->PackageInfo = NULL;
    if (Context->PackageInfo == NULL)
        return SEC_E_UNSUPPORTED_FUNCTION;

    Copy = TspAlloc(Context->PackageInfoLength);
    if (Copy == NULL)
        return STATUS_NO_MEMORY;

    RtlCopyMemory(Copy, Context->PackageInfo, Context->PackageInfoLength);

    Shift = (PUCHAR)Copy - (PUCHAR)Context->PackageInfo;
    if (Copy->Name != NULL)
        Copy->Name = (SEC_WCHAR*)((PUCHAR)Copy->Name + Shift);
    if (Copy->Comment != NULL)
        Copy->Comment = (SEC_WCHAR*)((PUCHAR)Copy->Comment + Shift);

    Info->PackageInfo = Copy;
    return STATUS_SUCCESS;
}


/**
 * @brief Context attributes, reached through credssp.dll with the high bit dropped.
 */
static
NTSTATUS
NTAPI
TspQueryContextAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    ULONG Attribute = ContextAttribute & ~SECPKG_ALT_ATTR;
    PTSP_USER_CONTEXT Context;
    PSecPkgContext_Sizes Sizes;
    PSecPkgContext_Lifespan Lifespan;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlEnterCriticalSection(&TspUserLock);

    Context = TspFindUserContext(ContextHandle);
    if (Context == NULL)
    {
        Status = SEC_E_INVALID_HANDLE;
        goto Quit;
    }

    switch (Attribute)
    {
        case SECPKG_ATTR_SIZES:
            Sizes = Buffer;
            RtlZeroMemory(Sizes, sizeof(*Sizes));
            Sizes->cbMaxToken = TSP_MAX_TOKEN;
            break;

        case SECPKG_ATTR_LIFESPAN:
            Lifespan = Buffer;
            ((PLARGE_INTEGER)&Lifespan->tsExpiry)->QuadPart = TSP_NEVER_EXPIRES;
            break;

        case SECPKG_ATTR_ACCESS_TOKEN:
            *(PHANDLE)Buffer = Context->Token;
            break;

        case SECPKG_ATTR_C_FULL_ACCESS_TOKEN & ~SECPKG_ALT_ATTR:
            *(PHANDLE)Buffer = (Context->FullToken != NULL) ? Context->FullToken : Context->Token;
            break;

        case SECPKG_ATTR_C_FULL_IDENT_TOKEN & ~SECPKG_ALT_ATTR:
            *(PHANDLE)Buffer = Context->IdentifyToken;
            break;

        case SECPKG_ATTR_SERVER_AUTH_FLAGS & ~SECPKG_ALT_ATTR:
            *(PULONG)Buffer = Context->Flags;
            break;

        case SECPKG_ATTR_CERT_TRUST_STATUS & ~SECPKG_ALT_ATTR:
            RtlCopyMemory(Buffer, Context->TrustStatus, sizeof(Context->TrustStatus));
            break;

        case SECPKG_ATTR_CREDS & ~SECPKG_ALT_ATTR:
        case SECPKG_ATTR_CREDS_2 & ~SECPKG_ALT_ATTR:
            Status = TspQueryClientCreds(Context, Buffer);
            break;

        case SECPKG_ATTR_NEGOTIATION_PACKAGE & ~SECPKG_ALT_ATTR:
            Status = TspQueryPackageInfo(Context, Buffer);
            break;

        default:
            Status = SEC_E_UNSUPPORTED_FUNCTION;
            break;
    }

Quit:
    RtlLeaveCriticalSection(&TspUserLock);
    return Status;
}


static
NTSTATUS
NTAPI
TspDeleteUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PTSP_USER_CONTEXT Context;

    RtlEnterCriticalSection(&TspUserLock);
    Context = TspFindUserContext(ContextHandle);
    if (Context != NULL)
        RemoveEntryList(&Context->Entry);
    RtlLeaveCriticalSection(&TspUserLock);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    TspFreeUserContext(Context);
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
TspMakeSignature(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber)
{
    UNREFERENCED_PARAMETER(ContextHandle);
    UNREFERENCED_PARAMETER(QualityOfProtection);
    UNREFERENCED_PARAMETER(MessageBuffers);
    UNREFERENCED_PARAMETER(MessageSequenceNumber);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


static
NTSTATUS
NTAPI
TspVerifySignature(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber,
    _Out_ PULONG QualityOfProtection)
{
    UNREFERENCED_PARAMETER(ContextHandle);
    UNREFERENCED_PARAMETER(MessageBuffers);
    UNREFERENCED_PARAMETER(MessageSequenceNumber);
    UNREFERENCED_PARAMETER(QualityOfProtection);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


static
NTSTATUS
NTAPI
TspSealMessage(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber)
{
    UNREFERENCED_PARAMETER(ContextHandle);
    UNREFERENCED_PARAMETER(QualityOfProtection);
    UNREFERENCED_PARAMETER(MessageBuffers);
    UNREFERENCED_PARAMETER(MessageSequenceNumber);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


static
NTSTATUS
NTAPI
TspUnsealMessage(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber,
    _Out_ PULONG QualityOfProtection)
{
    UNREFERENCED_PARAMETER(ContextHandle);
    UNREFERENCED_PARAMETER(MessageBuffers);
    UNREFERENCED_PARAMETER(MessageSequenceNumber);
    UNREFERENCED_PARAMETER(QualityOfProtection);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


static
NTSTATUS
NTAPI
TspCompleteAuthToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffer)
{
    UNREFERENCED_PARAMETER(ContextHandle);
    UNREFERENCED_PARAMETER(InputBuffer);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECPKG_USER_FUNCTION_TABLE TspUserFunctionTable =
{
    TspInstanceInit,
    TspInitUserModeContext,
    TspMakeSignature,
    TspVerifySignature,
    TspSealMessage,
    TspUnsealMessage,
    TspGetContextToken,
    TspQueryContextAttributes,
    TspCompleteAuthToken,
    TspDeleteUserModeContext,
    NULL,
    NULL,
    NULL,
    NULL
};


NTSTATUS
NTAPI
SpUserModeInitialize(
    _In_ ULONG LsaVersion,
    _Out_ PULONG PackageVersion,
    _Out_ PSECPKG_USER_FUNCTION_TABLE *ppTables,
    _Out_ PULONG pcTables)
{
    if (LsaVersion != SECPKG_INTERFACE_VERSION)
        return STATUS_INVALID_PARAMETER;

    *PackageVersion = SECPKG_INTERFACE_VERSION;
    *ppTables = &TspUserFunctionTable;
    *pcTables = 1;
    return STATUS_SUCCESS;
}
