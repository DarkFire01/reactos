/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security package manager: SSPI calls from clients to LSA mode packages
 */

#define LSASRV_SECURITY_PACKAGES
#include "lsasrv.h"
#include "sspmgr.h"

#include <ndk/umfuncs.h>

#define LSAP_HANDLE_CREDENTIAL  1
#define LSAP_HANDLE_CONTEXT     2

#define LSAP_SSPI_MAX_REQUEST   (1024 * 1024)
#define LSAP_SSPI_QUERY_BUFFER  512

typedef struct _LSAP_SSPI_HANDLE
{
    LIST_ENTRY Entry;
    PLSAP_LOGON_CONTEXT Owner;
    ULONG Kind;
    PLSAP_SECURITY_PACKAGE Package;
    LSA_SEC_HANDLE PackageHandle;
} LSAP_SSPI_HANDLE, *PLSAP_SSPI_HANDLE;

/* Growable reply blob */
typedef struct _LSAP_BLOB
{
    PUCHAR Data;
    ULONG Length;
    ULONG Capacity;
} LSAP_BLOB, *PLSAP_BLOB;

static LIST_ENTRY LsapSecurityPackageList;
static LIST_ENTRY LsapSspiHandleList;
static RTL_CRITICAL_SECTION LsapSspiLock;
static ULONG LsapNextSecurityPackageId;
static BOOLEAN LsapSecurityPackagesReady;

/* Owner of handles that code running inside lsass opens */
static LSAP_LOGON_CONTEXT LsapSelfContext;

LSA_SECPKG_FUNCTION_TABLE LsapSecpkgFunctions;


/* PACKAGE TABLE ************************************************************/

PLSAP_SECURITY_PACKAGE
LsapFindSecurityPackageById(
    _In_ ULONG PackageId)
{
    PLIST_ENTRY Entry;
    PLSAP_SECURITY_PACKAGE Package;

    for (Entry = LsapSecurityPackageList.Flink;
         Entry != &LsapSecurityPackageList;
         Entry = Entry->Flink)
    {
        Package = CONTAINING_RECORD(Entry, LSAP_SECURITY_PACKAGE, Entry);
        if (Package->Id == PackageId)
            return Package;
    }

    return NULL;
}


PLSAP_SECURITY_PACKAGE
LsapFindSecurityPackageByName(
    _In_ PCWSTR Name)
{
    PLIST_ENTRY Entry;
    PLSAP_SECURITY_PACKAGE Package;

    for (Entry = LsapSecurityPackageList.Flink;
         Entry != &LsapSecurityPackageList;
         Entry = Entry->Flink)
    {
        Package = CONTAINING_RECORD(Entry, LSAP_SECURITY_PACKAGE, Entry);
        if (Package->Info.Name != NULL && _wcsicmp(Package->Info.Name, Name) == 0)
            return Package;
    }

    return NULL;
}


static
PWSTR
LsapDuplicateString(
    _In_opt_ PCWSTR Source)
{
    PWSTR Copy;
    SIZE_T Size;

    if (Source == NULL)
        Source = L"";

    Size = (wcslen(Source) + 1) * sizeof(WCHAR);
    Copy = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
    if (Copy != NULL)
        RtlCopyMemory(Copy, Source, Size);

    return Copy;
}


static
NTSTATUS
LsapAddSecurityPackage(
    _In_ PSECPKG_FUNCTION_TABLE Table,
    _In_ PCWSTR DllName)
{
    PLSAP_SECURITY_PACKAGE Package;
    SECPKG_PARAMETERS Parameters;
    SecPkgInfoW Info;
    NTSTATUS Status;

    Package = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Package));
    if (Package == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Package->Id = LsapNextSecurityPackageId;
    Package->Table = Table;
    wcsncpy(Package->DllName, DllName, ARRAYSIZE(Package->DllName) - 1);

    RtlZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.Version = SECPKG_INTERFACE_VERSION;
    Parameters.MachineState = SECPKG_STATE_ENCRYPTION_PERMITTED |
                              SECPKG_STATE_STRONG_ENCRYPTION_PERMITTED |
                              SECPKG_STATE_STANDALONE;

    if (Table->Initialize != NULL)
    {
        Status = Table->Initialize(Package->Id, &Parameters, &LsapSecpkgFunctions);
        if (!NT_SUCCESS(Status))
        {
            WARN("Package %S failed to initialize (Status 0x%08lx)\n", DllName, Status);
            RtlFreeHeap(RtlGetProcessHeap(), 0, Package);
            return Status;
        }
    }

    RtlZeroMemory(&Info, sizeof(Info));
    Status = Table->GetInfo ? Table->GetInfo(&Info) : STATUS_NOT_IMPLEMENTED;
    if (!NT_SUCCESS(Status) || Info.Name == NULL)
    {
        WARN("Package %S has no info (Status 0x%08lx)\n", DllName, Status);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Package);
        return STATUS_UNSUCCESSFUL;
    }

    /* A name loaded twice keeps the first package */
    if (LsapFindSecurityPackageByName(Info.Name) != NULL)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Package);
        return STATUS_SUCCESS;
    }

    Package->Info = Info;
    Package->Info.Name = LsapDuplicateString(Info.Name);
    Package->Info.Comment = LsapDuplicateString(Info.Comment);

    InsertTailList(&LsapSecurityPackageList, &Package->Entry);
    LsapNextSecurityPackageId++;

    TRACE("Security package %S id %lu from %S\n", Package->Info.Name, Package->Id, DllName);
    return STATUS_SUCCESS;
}


static
VOID
LsapLoadSecurityPackageDll(
    _In_ PCWSTR Name)
{
    typedef NTSTATUS (NTAPI *PSP_LSA_MODE_INITIALIZE)(ULONG, PULONG, PSECPKG_FUNCTION_TABLE*, PULONG);
    PSP_LSA_MODE_INITIALIZE LsaModeInitialize;
    PSECPKG_FUNCTION_TABLE Tables = NULL;
    UNICODE_STRING DllName;
    ANSI_STRING ProcName;
    WCHAR Path[MAX_PATH];
    PVOID Module = NULL;
    ULONG PackageVersion = 0;
    ULONG TableCount = 0;
    ULONG Index;
    NTSTATUS Status;

    if (Name[0] == UNICODE_NULL)
        return;

    wcsncpy(Path, Name, ARRAYSIZE(Path) - 5);
    Path[ARRAYSIZE(Path) - 5] = UNICODE_NULL;
    if (wcschr(Path, L'.') == NULL)
        wcscat(Path, L".dll");

    RtlInitUnicodeString(&DllName, Path);
    Status = LdrLoadDll(NULL, NULL, &DllName, &Module);
    if (!NT_SUCCESS(Status))
    {
        WARN("Cannot load security package %S (Status 0x%08lx)\n", Path, Status);
        return;
    }

    RtlInitAnsiString(&ProcName, "SpLsaModeInitialize");
    Status = LdrGetProcedureAddress(Module, &ProcName, 0, (PVOID*)&LsaModeInitialize);
    if (!NT_SUCCESS(Status))
    {
        TRACE("%S is not a security package\n", Path);
        return;
    }

    Status = LsaModeInitialize(SECPKG_INTERFACE_VERSION, &PackageVersion, &Tables, &TableCount);
    if (!NT_SUCCESS(Status) || Tables == NULL)
    {
        WARN("SpLsaModeInitialize of %S failed (Status 0x%08lx)\n", Path, Status);
        return;
    }

    for (Index = 0; Index < TableCount; Index++)
        LsapAddSecurityPackage(&Tables[Index], Path);
}


static
NTSTATUS
NTAPI
LsapLoadPackageListValue(
    _In_ PWSTR ValueName,
    _In_ ULONG ValueType,
    _In_ PVOID ValueData,
    _In_ ULONG ValueLength,
    _In_ PVOID Context,
    _In_ PVOID EntryContext)
{
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(ValueLength);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(EntryContext);

    if (ValueType == REG_SZ && ValueData != NULL)
        LsapLoadSecurityPackageDll(ValueData);

    return STATUS_SUCCESS;
}


/* FUNCTIONS GIVEN TO PACKAGES **********************************************/

static
PLSAP_LOGON_CONTEXT
LsapResolveClient(
    _In_opt_ PLSA_CLIENT_REQUEST ClientRequest)
{
    if (ClientRequest != NULL)
        return (PLSAP_LOGON_CONTEXT)ClientRequest;

    return LsapGetCurrentCallContext();
}


static
NTSTATUS
NTAPI
LsapSpAllocateClientBuffer(
    _In_opt_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ ULONG LengthRequired,
    _Out_ PVOID *ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT Client = LsapResolveClient(ClientRequest);
    SIZE_T Size = LengthRequired;

    *ClientBaseAddress = NULL;
    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    return NtAllocateVirtualMemory(Client->ClientProcessHandle,
                                   ClientBaseAddress,
                                   0,
                                   &Size,
                                   MEM_COMMIT,
                                   PAGE_READWRITE);
}


static
NTSTATUS
NTAPI
LsapSpFreeClientBuffer(
    _In_opt_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_opt_ PVOID ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT Client = LsapResolveClient(ClientRequest);
    SIZE_T Size = 0;

    if (ClientBaseAddress == NULL)
        return STATUS_SUCCESS;
    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    return NtFreeVirtualMemory(Client->ClientProcessHandle,
                               &ClientBaseAddress,
                               &Size,
                               MEM_RELEASE);
}


static
NTSTATUS
NTAPI
LsapSpCopyToClientBuffer(
    _In_opt_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ ULONG Length,
    _In_ PVOID ClientBaseAddress,
    _In_ PVOID BufferToCopy)
{
    PLSAP_LOGON_CONTEXT Client = LsapResolveClient(ClientRequest);

    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    return NtWriteVirtualMemory(Client->ClientProcessHandle,
                                ClientBaseAddress,
                                BufferToCopy,
                                Length,
                                NULL);
}


static
NTSTATUS
NTAPI
LsapSpCopyFromClientBuffer(
    _In_opt_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ ULONG Length,
    _Out_ PVOID BufferToCopy,
    _In_ PVOID ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT Client = LsapResolveClient(ClientRequest);

    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    return NtReadVirtualMemory(Client->ClientProcessHandle,
                               ClientBaseAddress,
                               BufferToCopy,
                               Length,
                               NULL);
}


static
NTSTATUS
NTAPI
LsapSpDuplicateHandle(
    _In_ HANDLE SourceHandle,
    _Out_ PHANDLE DestinationHandle)
{
    PLSAP_LOGON_CONTEXT Client = LsapGetCurrentCallContext();

    *DestinationHandle = NULL;
    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    return NtDuplicateObject(NtCurrentProcess(),
                             SourceHandle,
                             Client->ClientProcessHandle,
                             DestinationHandle,
                             0,
                             0,
                             DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES);
}


static
NTSTATUS
NTAPI
LsapSpImpersonateClient(VOID)
{
    PLSAP_LOGON_CONTEXT Client = LsapGetCurrentCallContext();
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    HANDLE ProcessToken = NULL;
    HANDLE ImpersonationToken = NULL;
    NTSTATUS Status;

    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    /* Code inside lsass runs as itself already */
    if (Client == &LsapSelfContext)
        return RtlImpersonateSelf(SecurityImpersonation);

    Status = NtOpenProcessToken(Client->ClientProcessHandle, TOKEN_DUPLICATE, &ProcessToken);
    if (!NT_SUCCESS(Status))
        return Status;

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Qos.EffectiveOnly = FALSE;
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    ObjectAttributes.SecurityQualityOfService = &Qos;

    Status = NtDuplicateToken(ProcessToken,
                              TOKEN_IMPERSONATE | TOKEN_QUERY,
                              &ObjectAttributes,
                              FALSE,
                              TokenImpersonation,
                              &ImpersonationToken);
    NtClose(ProcessToken);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtSetInformationThread(NtCurrentThread(),
                                    ThreadImpersonationToken,
                                    &ImpersonationToken,
                                    sizeof(ImpersonationToken));
    NtClose(ImpersonationToken);
    return Status;
}


static
NTSTATUS
NTAPI
LsapSpMapBuffer(
    _In_ PSecBuffer InputBuffer,
    _Out_ PSecBuffer OutputBuffer)
{
    /* Request buffers are copied into LSA before the package runs */
    *OutputBuffer = *InputBuffer;
    return STATUS_SUCCESS;
}


static
PVOID
NTAPI
LsapSpAllocatePrivateHeap(
    _In_ SIZE_T Length)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
}


static
VOID
NTAPI
LsapSpFreePrivateHeap(
    _In_ PVOID Base)
{
    RtlFreeHeap(RtlGetProcessHeap(), 0, Base);
}


static
BOOLEAN
NTAPI
LsapSpGetCallInfo(
    _Out_ PSECPKG_CALL_INFO CallInfo)
{
    PLSAP_LOGON_CONTEXT Client = LsapGetCurrentCallContext();
    PLSA_SECPKG_FUNCTION_TABLE Base = LsapGetPackageDispatchTable();

    RtlZeroMemory(CallInfo, sizeof(*CallInfo));
    if (Client == NULL)
        return FALSE;

    if (!Base->GetCallInfo(CallInfo))
        return FALSE;

    if (Client == &LsapSelfContext)
        CallInfo->Attributes |= SECPKG_CALL_IN_PROC | SECPKG_CALL_IS_TCB;

    return TRUE;
}


static
NTSTATUS
NTAPI
LsapSpGetExtendedCallFlags(
    _Out_ PULONG Flags)
{
    SECPKG_CALL_INFO CallInfo;

    *Flags = 0;
    if (!LsapSpGetCallInfo(&CallInfo))
        return STATUS_INVALID_PARAMETER;

    *Flags = CallInfo.Attributes;
    return STATUS_SUCCESS;
}


static
VOID
NTAPI
LsapSpAuditLogon(
    _In_ NTSTATUS Status,
    _In_ NTSTATUS SubStatus,
    _In_ PUNICODE_STRING AccountName,
    _In_ PUNICODE_STRING AuthenticatingAuthority,
    _In_ PUNICODE_STRING WorkstationName,
    _In_opt_ PSID UserSid,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PTOKEN_SOURCE TokenSource,
    _In_ PLUID LogonId)
{
    UNREFERENCED_PARAMETER(SubStatus);
    UNREFERENCED_PARAMETER(AuthenticatingAuthority);
    UNREFERENCED_PARAMETER(WorkstationName);
    UNREFERENCED_PARAMETER(UserSid);
    UNREFERENCED_PARAMETER(TokenSource);
    UNREFERENCED_PARAMETER(LogonId);

    TRACE("Logon of %wZ type %d: 0x%08lx\n", AccountName, LogonType, Status);
}


/* Packages keep secrets in whole 8 byte blocks; a ragged tail stays as it is */
static
VOID
NTAPI
LsapSpProtectMemory(
    _Inout_updates_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    ULONG Blocks = Length & ~(RTL_ENCRYPT_MEMORY_SIZE - 1);

    if (Blocks != Length)
        WARN("Protecting %lu bytes leaves %lu in the clear\n", Length, Length - Blocks);
    if (Blocks != 0)
        RtlEncryptMemory(Buffer, Blocks, RTL_ENCRYPT_OPTION_SAME_PROCESS);
}


static
VOID
NTAPI
LsapSpUnprotectMemory(
    _Inout_updates_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    ULONG Blocks = Length & ~(RTL_ENCRYPT_MEMORY_SIZE - 1);

    if (Blocks != 0)
        RtlDecryptMemory(Buffer, Blocks, RTL_ENCRYPT_OPTION_SAME_PROCESS);
}


static
VOID
LsapInitSecpkgFunctionTable(VOID)
{
    PLSA_SECPKG_FUNCTION_TABLE Base = LsapGetPackageDispatchTable();

    RtlZeroMemory(&LsapSecpkgFunctions, sizeof(LsapSecpkgFunctions));

    LsapSecpkgFunctions.CreateLogonSession = Base->CreateLogonSession;
    LsapSecpkgFunctions.DeleteLogonSession = Base->DeleteLogonSession;
    LsapSecpkgFunctions.AddCredential = Base->AddCredential;
    LsapSecpkgFunctions.GetCredentials = Base->GetCredentials;
    LsapSecpkgFunctions.DeleteCredential = Base->DeleteCredential;
    LsapSecpkgFunctions.AllocateLsaHeap = Base->AllocateLsaHeap;
    LsapSecpkgFunctions.FreeLsaHeap = Base->FreeLsaHeap;
    LsapSecpkgFunctions.AllocateClientBuffer = LsapSpAllocateClientBuffer;
    LsapSecpkgFunctions.FreeClientBuffer = LsapSpFreeClientBuffer;
    LsapSecpkgFunctions.CopyToClientBuffer = LsapSpCopyToClientBuffer;
    LsapSecpkgFunctions.CopyFromClientBuffer = LsapSpCopyFromClientBuffer;
    LsapSecpkgFunctions.ImpersonateClient = LsapSpImpersonateClient;
    LsapSecpkgFunctions.DuplicateHandle = LsapSpDuplicateHandle;
    LsapSecpkgFunctions.GetClientInfo = Base->GetClientInfo;
    LsapSecpkgFunctions.MapBuffer = LsapSpMapBuffer;
    LsapSecpkgFunctions.AuditLogon = LsapSpAuditLogon;
    LsapSecpkgFunctions.FreeReturnBuffer = Base->FreeLsaHeap;
    LsapSecpkgFunctions.GetCallInfo = LsapSpGetCallInfo;
    LsapSecpkgFunctions.AllocatePrivateHeap = LsapSpAllocatePrivateHeap;
    LsapSecpkgFunctions.FreePrivateHeap = LsapSpFreePrivateHeap;
    LsapSecpkgFunctions.CreateTokenEx = (PLSA_CREATE_TOKEN_EX)LsapCreateTokenEx;
    LsapSecpkgFunctions.GetExtendedCallFlags = LsapSpGetExtendedCallFlags;
    LsapSecpkgFunctions.DuplicateTokenHandle = LsapSpDuplicateHandle;
    LsapSecpkgFunctions.LsaProtectMemory = LsapSpProtectMemory;
    LsapSecpkgFunctions.LsaUnprotectMemory = LsapSpUnprotectMemory;
}


/**
 * @brief Loads the security packages after the authentication packages.
 *
 * Negotiate is built in. msv1_0 and the entries of "Security Packages"
 * come in through SpLsaModeInitialize.
 */
NTSTATUS
LsapInitSecurityPackages(VOID)
{
    RTL_QUERY_REGISTRY_TABLE QueryTable[] =
    {
        {LsapLoadPackageListValue, 0, L"Authentication Packages", NULL, REG_NONE, NULL, 0},
        {LsapLoadPackageListValue, 0, L"Security Packages", NULL, REG_NONE, NULL, 0},
        {NULL, 0, NULL, NULL, REG_NONE, NULL, 0}
    };

    InitializeListHead(&LsapSecurityPackageList);
    InitializeListHead(&LsapSspiHandleList);
    RtlInitializeCriticalSection(&LsapSspiLock);

    LsapSelfContext.ClientProcessHandle = NtCurrentProcess();
    LsapSelfContext.TrustedCaller = TRUE;

    LsapInitSecpkgFunctionTable();

    LsapAddSecurityPackage(&NegFunctionTable, L"lsasrv.dll");

    RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                           L"Lsa",
                           QueryTable,
                           NULL,
                           NULL);

    LsapSecurityPackagesReady = TRUE;
    return STATUS_SUCCESS;
}


/**
 * @brief Gives every security package the primary credentials of a new logon.
 */
VOID
LsapSspAcceptCredentials(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PUNICODE_STRING AccountName,
    _In_ PLSAP_PRIMARY_CRED PrimaryCredentials)
{
    PLIST_ENTRY Entry;
    PLSAP_SECURITY_PACKAGE Package;
    NTSTATUS Status;

    /* Negotiate keeps the SYSTEM credentials as the machine account */
    LsapNegAcceptCredentials(PrimaryCredentials);

    if (!LsapSecurityPackagesReady)
        return;

    for (Entry = LsapSecurityPackageList.Flink;
         Entry != &LsapSecurityPackageList;
         Entry = Entry->Flink)
    {
        Package = CONTAINING_RECORD(Entry, LSAP_SECURITY_PACKAGE, Entry);
        if (Package->Table->AcceptCredentials == NULL)
            continue;

        Status = Package->Table->AcceptCredentials(LogonType,
                                                   AccountName,
                                                   (PSECPKG_PRIMARY_CRED)PrimaryCredentials,
                                                   NULL);
        if (!NT_SUCCESS(Status))
            WARN("%S refused the credentials of a new logon (0x%08lx)\n", Package->Info.Name, Status);
    }
}


/**
 * @brief Tells every security package that a logon session is gone.
 */
VOID
LsapSspLogonTerminated(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY Entry;
    PLSAP_SECURITY_PACKAGE Package;

    if (!LsapSecurityPackagesReady)
        return;

    for (Entry = LsapSecurityPackageList.Flink;
         Entry != &LsapSecurityPackageList;
         Entry = Entry->Flink)
    {
        Package = CONTAINING_RECORD(Entry, LSAP_SECURITY_PACKAGE, Entry);
        if (Package->Table->LogonTerminated != NULL)
            Package->Table->LogonTerminated(LogonId);
    }
}


/* HANDLES ******************************************************************/

static
PLSAP_SSPI_HANDLE
LsapReferenceSspiHandle(
    _In_ PLSAP_LOGON_CONTEXT Owner,
    _In_ ULONG64 Value,
    _In_ ULONG Kind)
{
    PLIST_ENTRY Entry;
    PLSAP_SSPI_HANDLE Handle;

    for (Entry = LsapSspiHandleList.Flink;
         Entry != &LsapSspiHandleList;
         Entry = Entry->Flink)
    {
        Handle = CONTAINING_RECORD(Entry, LSAP_SSPI_HANDLE, Entry);
        if ((ULONG64)(ULONG_PTR)Handle == Value &&
            Handle->Owner == Owner &&
            Handle->Kind == Kind)
        {
            return Handle;
        }
    }

    return NULL;
}


static
PLSAP_SSPI_HANDLE
LsapCreateSspiHandle(
    _In_ PLSAP_LOGON_CONTEXT Owner,
    _In_ ULONG Kind,
    _In_ PLSAP_SECURITY_PACKAGE Package,
    _In_ LSA_SEC_HANDLE PackageHandle)
{
    PLSAP_SSPI_HANDLE Handle;

    Handle = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Handle));
    if (Handle == NULL)
        return NULL;

    Handle->Owner = Owner;
    Handle->Kind = Kind;
    Handle->Package = Package;
    Handle->PackageHandle = PackageHandle;
    InsertTailList(&LsapSspiHandleList, &Handle->Entry);
    return Handle;
}


static
VOID
LsapCloseSspiHandle(
    _In_ PLSAP_SSPI_HANDLE Handle)
{
    PSECPKG_FUNCTION_TABLE Table = Handle->Package->Table;

    if (Handle->Kind == LSAP_HANDLE_CONTEXT)
    {
        if (Table->DeleteContext != NULL)
            Table->DeleteContext(Handle->PackageHandle);
    }
    else
    {
        if (Table->FreeCredentialsHandle != NULL)
            Table->FreeCredentialsHandle(Handle->PackageHandle);
    }

    RemoveEntryList(&Handle->Entry);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Handle);
}


/* BLOB HELPERS *************************************************************/

static
BOOLEAN
LsapBlobRange(
    _In_ ULONG Total,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    if (Length == 0)
        return TRUE;

    return (Offset <= Total && Length <= Total - Offset);
}


static
BOOLEAN
LsapBlobReserve(
    _Inout_ PLSAP_BLOB Blob,
    _In_ ULONG Extra)
{
    PUCHAR Data;
    ULONG Capacity;

    if (Blob->Length + Extra <= Blob->Capacity)
        return TRUE;

    Capacity = max(Blob->Capacity * 2, Blob->Length + Extra + 256);
    Data = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Capacity);
    if (Data == NULL)
        return FALSE;

    if (Blob->Data != NULL)
    {
        RtlCopyMemory(Data, Blob->Data, Blob->Length);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Blob->Data);
    }

    Blob->Data = Data;
    Blob->Capacity = Capacity;
    return TRUE;
}


/* Appends data aligned to 8 bytes; offset 0 is only ever the fixed header */
static
BOOLEAN
LsapBlobAppend(
    _Inout_ PLSAP_BLOB Blob,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_opt_ PULONG Offset)
{
    ULONG Start = ALIGN_UP_BY(Blob->Length, 8);

    if (!LsapBlobReserve(Blob, (Start - Blob->Length) + Length + 8))
        return FALSE;

    if (Data != NULL)
        RtlCopyMemory(Blob->Data + Start, Data, Length);
    else
        RtlZeroMemory(Blob->Data + Start, Length);

    Blob->Length = Start + Length;
    if (Offset != NULL)
        *Offset = Start;
    return TRUE;
}


static
BOOLEAN
LsapBlobAppendString(
    _Inout_ PLSAP_BLOB Blob,
    _In_opt_ PCWSTR String,
    _Out_ PULONG Offset)
{
    if (String == NULL)
        String = L"";

    return LsapBlobAppend(Blob, String, (ULONG)(wcslen(String) + 1) * sizeof(WCHAR), Offset);
}


static
VOID
LsapFreeSecBufferDesc(
    _Inout_ PSecBufferDesc Desc,
    _In_reads_opt_(Desc->cBuffers) PVOID *Owned)
{
    ULONG Index;

    if (Desc->pBuffers == NULL)
        return;

    for (Index = 0; Index < Desc->cBuffers; Index++)
    {
        if (Owned != NULL && Owned[Index] != NULL)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Owned[Index]);
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Desc->pBuffers);
    Desc->pBuffers = NULL;
}


/* Builds input buffers in LSA memory from the request blob */
static
NTSTATUS
LsapUnpackInputBuffers(
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _In_ ULONG Count,
    _In_ ULONG ArrayOffset,
    _Out_ PSecBufferDesc Desc)
{
    PLSA_SSPI_BUFFER Wire;
    ULONG Index;

    Desc->ulVersion = SECBUFFER_VERSION;
    Desc->cBuffers = 0;
    Desc->pBuffers = NULL;

    if (Count == 0)
        return STATUS_SUCCESS;

    if (Count > 16 || !LsapBlobRange(Length, ArrayOffset, Count * sizeof(*Wire)))
        return STATUS_INVALID_PARAMETER;

    Desc->pBuffers = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(SecBuffer));
    if (Desc->pBuffers == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Wire = (PLSA_SSPI_BUFFER)(Request + ArrayOffset);
    for (Index = 0; Index < Count; Index++)
    {
        if (!LsapBlobRange(Length, Wire[Index].Offset, Wire[Index].Length))
            return STATUS_INVALID_PARAMETER;

        Desc->pBuffers[Index].BufferType = Wire[Index].BufferType;
        Desc->pBuffers[Index].cbBuffer = Wire[Index].Length;
        Desc->pBuffers[Index].pvBuffer = Wire[Index].Length ? Request + Wire[Index].Offset : NULL;
    }

    Desc->cBuffers = Count;
    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapPrepareOutputBuffers(
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _In_ ULONG Count,
    _In_ ULONG ArrayOffset,
    _Out_ PSecBufferDesc Desc,
    _Out_ PVOID **Owned)
{
    PLSA_SSPI_BUFFER Wire;
    ULONG Index;
    ULONG Size;

    Desc->ulVersion = SECBUFFER_VERSION;
    Desc->cBuffers = 0;
    Desc->pBuffers = NULL;
    *Owned = NULL;

    if (Count == 0)
        return STATUS_SUCCESS;

    if (Count > 16 || !LsapBlobRange(Length, ArrayOffset, Count * sizeof(*Wire)))
        return STATUS_INVALID_PARAMETER;

    Desc->pBuffers = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(SecBuffer));
    *Owned = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(PVOID));
    if (Desc->pBuffers == NULL || *Owned == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Desc->cBuffers = Count;

    Wire = (PLSA_SSPI_BUFFER)(Request + ArrayOffset);
    for (Index = 0; Index < Count; Index++)
    {
        Size = min(Wire[Index].MaximumLength, 0x100000);
        Desc->pBuffers[Index].BufferType = Wire[Index].BufferType;
        Desc->pBuffers[Index].cbBuffer = Size;

        /* Zero capacity means the package allocates the buffer */
        if (Size != 0)
        {
            (*Owned)[Index] = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size);
            if ((*Owned)[Index] == NULL)
                return STATUS_INSUFFICIENT_RESOURCES;
            Desc->pBuffers[Index].pvBuffer = (*Owned)[Index];
        }
    }

    return STATUS_SUCCESS;
}


/* Copies output buffers into the reply and frees what packages allocated */
static
NTSTATUS
LsapPackOutputBuffers(
    _Inout_ PLSAP_BLOB Reply,
    _In_ PSecBufferDesc Desc,
    _In_reads_opt_(Desc->cBuffers) PVOID *Owned,
    _Out_ PULONG ArrayOffset)
{
    LSA_SSPI_BUFFER Wire;
    PSecBuffer Buffer;
    ULONG Index;
    ULONG DataOffset;
    ULONG Offset;

    if (!LsapBlobAppend(Reply, NULL, Desc->cBuffers * sizeof(LSA_SSPI_BUFFER), ArrayOffset))
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Index = 0; Index < Desc->cBuffers; Index++)
    {
        Buffer = &Desc->pBuffers[Index];

        DataOffset = 0;
        if (Buffer->cbBuffer != 0 && Buffer->pvBuffer != NULL)
        {
            if (!LsapBlobAppend(Reply, Buffer->pvBuffer, Buffer->cbBuffer, &DataOffset))
                return STATUS_INSUFFICIENT_RESOURCES;
        }

        Wire.BufferType = Buffer->BufferType;
        Wire.Length = DataOffset ? Buffer->cbBuffer : 0;
        Wire.Offset = DataOffset;
        Wire.MaximumLength = Wire.Length;

        Offset = *ArrayOffset + Index * sizeof(Wire);
        RtlCopyMemory(Reply->Data + Offset, &Wire, sizeof(Wire));

        /* A buffer the package allocated replaces the one LSA passed */
        if (Buffer->pvBuffer != NULL && (Owned == NULL || Buffer->pvBuffer != Owned[Index]))
        {
            LsapSecpkgFunctions.FreeLsaHeap(Buffer->pvBuffer);
            Buffer->pvBuffer = NULL;
        }
    }

    return STATUS_SUCCESS;
}


/* OPERATIONS ***************************************************************/

static
NTSTATUS
LsapSspiEnumeratePackages(
    _Inout_ PLSAP_BLOB Reply)
{
    LSA_SSPI_PACKAGE Wire;
    PLSAP_SECURITY_PACKAGE Package;
    PLIST_ENTRY Entry;
    ULONG Count = 0;
    ULONG Index = 0;

    for (Entry = LsapSecurityPackageList.Flink;
         Entry != &LsapSecurityPackageList;
         Entry = Entry->Flink)
    {
        Count++;
    }

    if (!LsapBlobAppend(Reply, NULL, FIELD_OFFSET(LSA_SSPI_ENUM_REPLY, Packages[Count]), NULL))
        return STATUS_INSUFFICIENT_RESOURCES;

    ((PLSA_SSPI_ENUM_REPLY)Reply->Data)->PackageCount = Count;

    for (Entry = LsapSecurityPackageList.Flink;
         Entry != &LsapSecurityPackageList;
         Entry = Entry->Flink, Index++)
    {
        Package = CONTAINING_RECORD(Entry, LSAP_SECURITY_PACKAGE, Entry);

        Wire.PackageId = Package->Id;
        Wire.Capabilities = Package->Info.fCapabilities;
        Wire.Version = Package->Info.wVersion;
        Wire.RpcId = Package->Info.wRPCID;
        Wire.MaxToken = Package->Info.cbMaxToken;
        if (!LsapBlobAppendString(Reply, Package->Info.Name, &Wire.NameOffset) ||
            !LsapBlobAppendString(Reply, Package->Info.Comment, &Wire.CommentOffset) ||
            !LsapBlobAppendString(Reply, Package->DllName, &Wire.DllNameOffset))
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        RtlCopyMemory(&((PLSA_SSPI_ENUM_REPLY)Reply->Data)->Packages[Index], &Wire, sizeof(Wire));
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapSspiAcquireCredentials(
    _In_ PLSAP_LOGON_CONTEXT Client,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _Inout_ PLSAP_BLOB Reply)
{
    PLSA_SSPI_ACQUIRE_REQUEST In = (PLSA_SSPI_ACQUIRE_REQUEST)Request;
    LSA_SSPI_ACQUIRE_REPLY Out;
    PLSAP_SECURITY_PACKAGE Package;
    PLSAP_SSPI_HANDLE Handle;
    UNICODE_STRING Principal;
    LSA_SEC_HANDLE PackageHandle = 0;
    TimeStamp Expiry = {0, 0};
    LUID LogonId;
    NTSTATUS Status;

    if (Length < sizeof(*In) || !LsapBlobRange(Length, In->PrincipalOffset, In->PrincipalLength) ||
        In->PrincipalLength > 0xFFFE)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Package = LsapFindSecurityPackageById(In->PackageId);
    if (Package == NULL || Package->Table->SpAcquireCredentialsHandle == NULL)
        return SEC_E_SECPKG_NOT_FOUND;

    Principal.Length = (USHORT)In->PrincipalLength;
    Principal.MaximumLength = Principal.Length;
    Principal.Buffer = In->PrincipalLength ? (PWSTR)(Request + In->PrincipalOffset) : NULL;
    LogonId = In->LogonId;

    Status = Package->Table->SpAcquireCredentialsHandle(Principal.Length ? &Principal : NULL,
                                                        In->CredentialUse,
                                                        &LogonId,
                                                        (PVOID)(ULONG_PTR)In->AuthData,
                                                        NULL,
                                                        NULL,
                                                        &PackageHandle,
                                                        &Expiry);
    if (!NT_SUCCESS(Status))
        return Status;

    Handle = LsapCreateSspiHandle(Client, LSAP_HANDLE_CREDENTIAL, Package, PackageHandle);
    if (Handle == NULL)
    {
        Package->Table->FreeCredentialsHandle(PackageHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Out.CredentialHandle = (ULONG_PTR)Handle;
    RtlCopyMemory(&Out.Expiry, &Expiry, sizeof(Out.Expiry));
    if (!LsapBlobAppend(Reply, &Out, sizeof(Out), NULL))
    {
        LsapCloseSspiHandle(Handle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    return Status;
}


static
NTSTATUS
LsapSspiCloseHandle(
    _In_ PLSAP_LOGON_CONTEXT Client,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _In_ ULONG Kind)
{
    PLSA_SSPI_HANDLE_REQUEST In = (PLSA_SSPI_HANDLE_REQUEST)Request;
    PLSAP_SSPI_HANDLE Handle;

    if (Length < sizeof(*In))
        return STATUS_INVALID_PARAMETER;

    Handle = LsapReferenceSspiHandle(Client, In->Handle, Kind);
    if (Handle == NULL)
        return SEC_E_INVALID_HANDLE;

    LsapCloseSspiHandle(Handle);
    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapSspiProcessContext(
    _In_ PLSAP_LOGON_CONTEXT Client,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _In_ BOOLEAN Accept,
    _Inout_ PLSAP_BLOB Reply)
{
    PLSA_SSPI_CONTEXT_REQUEST In = (PLSA_SSPI_CONTEXT_REQUEST)Request;
    LSA_SSPI_CONTEXT_REPLY Out;
    PLSAP_SSPI_HANDLE Credential = NULL;
    PLSAP_SSPI_HANDLE Context = NULL;
    PLSAP_SECURITY_PACKAGE Package = NULL;
    SecBufferDesc InputDesc;
    SecBufferDesc OutputDesc;
    PVOID *Owned = NULL;
    UNICODE_STRING Target;
    LSA_SEC_HANDLE CredentialHandle = 0;
    LSA_SEC_HANDLE ContextHandle = 0;
    LSA_SEC_HANDLE NewContextHandle = 0;
    LSA_SEC_HANDLE MechHandle;
    ULONG MechPackageId;
    ULONG Attributes = 0;
    TimeStamp Expiry = {0, 0};
    BOOLEAN Mapped = FALSE;
    SecBuffer ContextData = {0, 0, NULL};
    NTSTATUS PackStatus;
    NTSTATUS Status;

    RtlZeroMemory(&InputDesc, sizeof(InputDesc));
    RtlZeroMemory(&OutputDesc, sizeof(OutputDesc));
    RtlZeroMemory(&Out, sizeof(Out));

    if (Length < sizeof(*In) || !LsapBlobRange(Length, In->TargetOffset, In->TargetLength) ||
        In->TargetLength > 0xFFFE)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (In->ContextHandle != 0)
    {
        Context = LsapReferenceSspiHandle(Client, In->ContextHandle, LSAP_HANDLE_CONTEXT);
        if (Context == NULL)
            return SEC_E_INVALID_HANDLE;
        ContextHandle = Context->PackageHandle;
        Package = Context->Package;
    }

    if (In->CredentialHandle != 0)
    {
        Credential = LsapReferenceSspiHandle(Client, In->CredentialHandle, LSAP_HANDLE_CREDENTIAL);
        if (Credential == NULL)
            return SEC_E_INVALID_HANDLE;
        CredentialHandle = Credential->PackageHandle;
        if (Context == NULL)
            Package = Credential->Package;
    }

    if (Context == NULL && Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    /* Negotiate hands its context over to the mechanism once it is done */
    if (Credential != NULL && Context != NULL && Credential->Package != Context->Package)
        CredentialHandle = 0;

    if ((Accept && Package->Table->AcceptLsaModeContext == NULL) ||
        (!Accept && Package->Table->InitLsaModeContext == NULL))
    {
        return SEC_E_UNSUPPORTED_FUNCTION;
    }

    Status = LsapUnpackInputBuffers(Request, Length, In->InputCount, In->InputOffset, &InputDesc);
    if (NT_SUCCESS(Status))
    {
        Status = LsapPrepareOutputBuffers(Request,
                                          Length,
                                          In->OutputCount,
                                          In->OutputOffset,
                                          &OutputDesc,
                                          &Owned);
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    Target.Length = (USHORT)In->TargetLength;
    Target.MaximumLength = Target.Length;
    Target.Buffer = In->TargetLength ? (PWSTR)(Request + In->TargetOffset) : NULL;

    if (Accept)
    {
        Status = Package->Table->AcceptLsaModeContext(CredentialHandle,
                                                      ContextHandle,
                                                      &InputDesc,
                                                      In->ContextRequirements,
                                                      In->TargetDataRep,
                                                      &NewContextHandle,
                                                      &OutputDesc,
                                                      &Attributes,
                                                      &Expiry,
                                                      &Mapped,
                                                      &ContextData);
    }
    else
    {
        Status = Package->Table->InitLsaModeContext(CredentialHandle,
                                                    ContextHandle,
                                                    &Target,
                                                    In->ContextRequirements,
                                                    In->TargetDataRep,
                                                    &InputDesc,
                                                    &NewContextHandle,
                                                    &OutputDesc,
                                                    &Attributes,
                                                    &Expiry,
                                                    &Mapped,
                                                    &ContextData);
    }

    if (Context == NULL && NewContextHandle != 0)
    {
        if (NT_SUCCESS(Status))
        {
            Context = LsapCreateSspiHandle(Client, LSAP_HANDLE_CONTEXT, Package, NewContextHandle);
            if (Context == NULL)
            {
                Package->Table->DeleteContext(NewContextHandle);
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
        }
        else if (Package->Table->DeleteContext != NULL)
        {
            Package->Table->DeleteContext(NewContextHandle);
        }
    }
    else if (Context != NULL && NewContextHandle != 0)
    {
        Context->PackageHandle = NewContextHandle;
    }

    if (Context != NULL && Context->Package->Table == &NegFunctionTable &&
        NegDetachMechContext(Context->PackageHandle, &MechPackageId, &MechHandle))
    {
        Context->Package = LsapFindSecurityPackageById(MechPackageId);
        Context->PackageHandle = MechHandle;
        ASSERT(Context->Package != NULL);
    }

    Out.ContextHandle = (Context != NULL) ? (ULONG_PTR)Context : 0;
    Out.PackageId = (Context != NULL) ? Context->Package->Id : Package->Id;
    Out.ContextAttributes = Attributes;
    RtlCopyMemory(&Out.Expiry, &Expiry, sizeof(Out.Expiry));
    Out.MappedContext = Mapped;
    Out.OutputCount = OutputDesc.cBuffers;

    if (!LsapBlobAppend(Reply, &Out, sizeof(Out), NULL))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    if (Mapped && ContextData.pvBuffer != NULL)
    {
        Out.ContextDataLength = ContextData.cbBuffer;
        if (!LsapBlobAppend(Reply, ContextData.pvBuffer, ContextData.cbBuffer, &Out.ContextDataOffset))
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    PackStatus = LsapPackOutputBuffers(Reply, &OutputDesc, Owned, &Out.OutputOffset);
    if (!NT_SUCCESS(PackStatus))
        Status = PackStatus;

    RtlCopyMemory(Reply->Data, &Out, sizeof(Out));

Quit:
    if (ContextData.pvBuffer != NULL)
    {
        RtlSecureZeroMemory(ContextData.pvBuffer, ContextData.cbBuffer);
        LsapSecpkgFunctions.FreeLsaHeap(ContextData.pvBuffer);
    }

    LsapFreeSecBufferDesc(&InputDesc, NULL);
    LsapFreeSecBufferDesc(&OutputDesc, Owned);
    if (Owned != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Owned);

    return Status;
}


static
NTSTATUS
LsapSspiQueryAttributes(
    _In_ PLSAP_LOGON_CONTEXT Client,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _In_ ULONG Kind,
    _Inout_ PLSAP_BLOB Reply)
{
    PLSA_SSPI_HANDLE_REQUEST In = (PLSA_SSPI_HANDLE_REQUEST)Request;
    LSA_SSPI_QUERY_REPLY Out;
    PLSAP_SSPI_HANDLE Handle;
    PSECPKG_FUNCTION_TABLE Table;
    PVOID Buffer;
    NTSTATUS Status;

    if (Length < sizeof(*In))
        return STATUS_INVALID_PARAMETER;

    Handle = LsapReferenceSspiHandle(Client, In->Handle, Kind);
    if (Handle == NULL)
        return SEC_E_INVALID_HANDLE;

    Table = Handle->Package->Table;
    if ((Kind == LSAP_HANDLE_CONTEXT && Table->SpQueryContextAttributes == NULL) ||
        (Kind == LSAP_HANDLE_CREDENTIAL && Table->SpQueryCredentialsAttributes == NULL))
    {
        return SEC_E_UNSUPPORTED_FUNCTION;
    }

    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, LSAP_SSPI_QUERY_BUFFER);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Kind == LSAP_HANDLE_CONTEXT)
        Status = Table->SpQueryContextAttributes(Handle->PackageHandle, In->Attribute, Buffer);
    else
        Status = Table->SpQueryCredentialsAttributes(Handle->PackageHandle, In->Attribute, Buffer);

    if (NT_SUCCESS(Status))
    {
        Out.Length = LSAP_SSPI_QUERY_BUFFER;
        if (LsapBlobAppend(Reply, &Out, sizeof(Out), NULL) &&
            LsapBlobAppend(Reply, Buffer, LSAP_SSPI_QUERY_BUFFER, &Out.Offset))
        {
            RtlCopyMemory(Reply->Data, &Out, sizeof(Out));
        }
        else
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    return Status;
}


static
NTSTATUS
LsapSspiDispatch(
    _In_ PLSAP_LOGON_CONTEXT Client,
    _In_ PCLIENT_ID ClientId,
    _In_ ULONG Function,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _Inout_ PLSAP_BLOB Reply)
{
    LSAP_SAVED_CALL SavedCall;
    NTSTATUS Status;

    if (!LsapSecurityPackagesReady)
        return STATUS_INVALID_SERVER_STATE;

    RtlEnterCriticalSection(&LsapSspiLock);
    LsapPushCallContext(Client, ClientId, &SavedCall);

    switch (Function)
    {
        case LsaSspiEnumeratePackages:
            Status = LsapSspiEnumeratePackages(Reply);
            break;

        case LsaSspiAcquireCredentials:
            Status = LsapSspiAcquireCredentials(Client, Request, Length, Reply);
            break;

        case LsaSspiFreeCredentials:
            Status = LsapSspiCloseHandle(Client, Request, Length, LSAP_HANDLE_CREDENTIAL);
            break;

        case LsaSspiInitializeContext:
            Status = LsapSspiProcessContext(Client, Request, Length, FALSE, Reply);
            break;

        case LsaSspiAcceptContext:
            Status = LsapSspiProcessContext(Client, Request, Length, TRUE, Reply);
            break;

        case LsaSspiDeleteContext:
            Status = LsapSspiCloseHandle(Client, Request, Length, LSAP_HANDLE_CONTEXT);
            break;

        case LsaSspiQueryContextAttributes:
            Status = LsapSspiQueryAttributes(Client, Request, Length, LSAP_HANDLE_CONTEXT, Reply);
            break;

        case LsaSspiQueryCredentialsAttributes:
            Status = LsapSspiQueryAttributes(Client, Request, Length, LSAP_HANDLE_CREDENTIAL, Reply);
            break;

        default:
            Status = SEC_E_UNSUPPORTED_FUNCTION;
            break;
    }

    LsapPopCallContext(&SavedCall);
    RtlLeaveCriticalSection(&LsapSspiLock);

    return Status;
}


static
NTSTATUS
LsapReturnReply(
    _In_ HANDLE ProcessHandle,
    _In_ PLSAP_BLOB Reply,
    _Out_ PVOID *ReplyBuffer,
    _Out_ PULONG ReplyLength)
{
    SIZE_T Size;
    NTSTATUS Status;

    *ReplyBuffer = NULL;
    *ReplyLength = 0;

    if (Reply->Length == 0)
        return STATUS_SUCCESS;

    Size = Reply->Length;
    Status = NtAllocateVirtualMemory(ProcessHandle, ReplyBuffer, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtWriteVirtualMemory(ProcessHandle, *ReplyBuffer, Reply->Data, Reply->Length, NULL);
    if (!NT_SUCCESS(Status))
    {
        Size = 0;
        NtFreeVirtualMemory(ProcessHandle, ReplyBuffer, &Size, MEM_RELEASE);
        *ReplyBuffer = NULL;
        return Status;
    }

    *ReplyLength = Reply->Length;
    return STATUS_SUCCESS;
}


/**
 * @brief Handles an SSPI request that came over the authentication port.
 */
NTSTATUS
LsapSspiCall(
    _Inout_ PLSA_API_MSG RequestMsg,
    _In_ PLSAP_LOGON_CONTEXT LogonContext)
{
    LSAP_BLOB Reply = {NULL, 0, 0};
    PUCHAR Request = NULL;
    ULONG Function;
    ULONG Length;
    PVOID RequestBuffer;
    NTSTATUS ReplyStatus;
    NTSTATUS Status;

    Function = RequestMsg->SspiCall.Request.Function;
    Length = RequestMsg->SspiCall.Request.RequestLength;
    RequestBuffer = RequestMsg->SspiCall.Request.RequestBuffer;

    RequestMsg->SspiCall.Reply.ReplyBuffer = NULL;
    RequestMsg->SspiCall.Reply.ReplyLength = 0;

    if (LogonContext == NULL)
        return STATUS_ACCESS_DENIED;

    if (Length > LSAP_SSPI_MAX_REQUEST)
        return STATUS_INVALID_PARAMETER;

    if (Length != 0)
    {
        Request = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (Request == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     RequestBuffer,
                                     Request,
                                     Length,
                                     NULL);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Status = LsapSspiDispatch(LogonContext, &RequestMsg->h.ClientId, Function, Request, Length, &Reply);

    ReplyStatus = LsapReturnReply(LogonContext->ClientProcessHandle,
                                  &Reply,
                                  &RequestMsg->SspiCall.Reply.ReplyBuffer,
                                  &RequestMsg->SspiCall.Reply.ReplyLength);
    if (!NT_SUCCESS(ReplyStatus))
        Status = ReplyStatus;

Quit:
    if (Request != NULL)
    {
        RtlSecureZeroMemory(Request, Length);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Request);
    }
    if (Reply.Data != NULL)
    {
        RtlSecureZeroMemory(Reply.Data, Reply.Capacity);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Reply.Data);
    }

    return Status;
}


/**
 * @brief Entry for SSPI callers that run inside lsass.
 *
 * The authentication port has one thread, so packages that call SSPI from
 * within a request come here instead. The reply is allocated with
 * NtAllocateVirtualMemory like a port reply.
 */
NTSTATUS
NTAPI
LsaISspiDirectCall(
    _In_ ULONG Function,
    _In_reads_bytes_(RequestLength) PVOID Request,
    _In_ ULONG RequestLength,
    _Out_ PVOID *ReplyBuffer,
    _Out_ PULONG ReplyLength)
{
    LSAP_BLOB Reply = {NULL, 0, 0};
    CLIENT_ID ClientId;
    NTSTATUS ReplyStatus;
    NTSTATUS Status;

    *ReplyBuffer = NULL;
    *ReplyLength = 0;

    ClientId = NtCurrentTeb()->ClientId;

    Status = LsapSspiDispatch(&LsapSelfContext, &ClientId, Function, Request, RequestLength, &Reply);

    ReplyStatus = LsapReturnReply(NtCurrentProcess(), &Reply, ReplyBuffer, ReplyLength);
    if (!NT_SUCCESS(ReplyStatus))
        Status = ReplyStatus;

    if (Reply.Data != NULL)
    {
        RtlSecureZeroMemory(Reply.Data, Reply.Capacity);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Reply.Data);
    }

    return Status;
}


/**
 * @brief Closes the SSPI handles of a client whose port connection went away.
 */
VOID
LsapSspiCleanupClient(
    _In_ PLSAP_LOGON_CONTEXT LogonContext)
{
    PLIST_ENTRY Entry;
    PLSAP_SSPI_HANDLE Handle;
    LSAP_SAVED_CALL SavedCall;
    CLIENT_ID ClientId = {0};
    ULONG Pass;

    if (!LsapSecurityPackagesReady)
        return;

    RtlEnterCriticalSection(&LsapSspiLock);
    LsapPushCallContext(LogonContext, &ClientId, &SavedCall);

    /* Contexts first, they may reference credentials */
    for (Pass = 0; Pass < 2; Pass++)
    {
        Entry = LsapSspiHandleList.Flink;
        while (Entry != &LsapSspiHandleList)
        {
            Handle = CONTAINING_RECORD(Entry, LSAP_SSPI_HANDLE, Entry);
            Entry = Entry->Flink;

            if (Handle->Owner != LogonContext)
                continue;
            if (Handle->Kind != (Pass == 0 ? LSAP_HANDLE_CONTEXT : LSAP_HANDLE_CREDENTIAL))
                continue;

            LsapCloseSspiHandle(Handle);
        }
    }

    LsapPopCallContext(&SavedCall);
    RtlLeaveCriticalSection(&LsapSspiLock);
}


/**
 * @brief Applies remote UAC to a token a package built for a network logon.
 *
 * @param[in,out] TokenHandle
 * The token. Replaced by a filtered token when remote UAC applies.
 *
 * @param[in] SupplementalInfo
 * Extra token data from the authenticating domain. Not used for local accounts.
 *
 * @param[out] Flags
 * Receives 1 when the token was replaced.
 */
NTSTATUS
NTAPI
LsaISetSupplementalTokenInfo(
    _Inout_ PHANDLE TokenHandle,
    _In_opt_ PVOID SupplementalInfo,
    _Out_opt_ PULONG Flags)
{
    TOKEN_STATISTICS Statistics;
    HANDLE Original = *TokenHandle;
    ULONG Length;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(SupplementalInfo);

    if (Flags != NULL)
        *Flags = 0;

    Status = NtQueryInformationToken(*TokenHandle,
                                     TokenStatistics,
                                     &Statistics,
                                     sizeof(Statistics),
                                     &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Remote UAC only concerns network logons, which get impersonation tokens */
    if (Statistics.TokenType != TokenImpersonation)
        return STATUS_SUCCESS;

    Status = LsapFilterNetworkToken(TokenHandle);
    if (NT_SUCCESS(Status) && Flags != NULL && *TokenHandle != Original)
        *Flags = 1;

    return Status;
}

/* EOF */
