/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Key isolation client: forwards provider calls to the KeyIso service
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptprov.h"

#include <ntsecapi.h>
#include <ndk/obfuncs.h>
#include <pseh/pseh2.h>
#include <keyiso_c.h>

WINE_DEFAULT_DEBUG_CHANNEL(ncryptprov);

/* Fixed ncalrpc endpoint the service also listens on */
#define NKP_KEYISO_FIXED_ENDPOINT   L"keyiso"

/* Extra binding attempts after a transient failure */
#define NKP_KEYISO_BIND_RETRIES     3

/* Longest algorithm name copied out of an enumeration, in characters */
#define NKP_MAX_ALG_NAME_CHARS      512

/* Post quantum signature padding flag */
#define NKP_PAD_PQDSA_FLAG          0x00000020

/* Claim types that accept parameter buffers */
#define NKP_CLAIM_TYPE_ONE_PARAM    5
#define NKP_CLAIM_TYPE_FIVE_PARAMS  6

/* Security QOS, version 4 layout */
typedef struct _NKP_SECURITY_QOS
{
    ULONG Version;
    ULONG Capabilities;
    ULONG IdentityTracking;
    ULONG ImpersonationType;
    ULONG AdditionalSecurityInfoType;
    PVOID AdditionalSecurityInfo;
    PVOID Sid;
    ULONG EffectiveOnly;
} NKP_SECURITY_QOS;

/* Enumeration state handed to a caller; the server keeps the real state */
typedef struct _NKP_ENUM_STATE_ENTRY
{
    LIST_ENTRY Link;
    ULONGLONG *Box;
} NKP_ENUM_STATE_ENTRY, *PNKP_ENUM_STATE_ENTRY;

static PRTL_CRITICAL_SECTION NkpClientLock;
static LIST_ENTRY NkpEnumStates = { &NkpEnumStates, &NkpEnumStates };
static RPC_BINDING_HANDLE NkpKeyIsoBinding;
static KEYISO_CONTEXT_HANDLE NkpKeyIsoContext;
static BOOLEAN NkpKeyIsoBound;

typedef struct _NKP_STATUS_MAP
{
    ULONG From;
    ULONG To;
} NKP_STATUS_MAP;

/* Win32 and NT failures and the NTE_ value a CNG caller sees instead */
static const NKP_STATUS_MAP NkpStatusMap[] =
{
    { ERROR_FILE_NOT_FOUND, (ULONG)NTE_NOT_FOUND },
    { ERROR_PATH_NOT_FOUND, (ULONG)NTE_NOT_FOUND },
    { ERROR_ACCESS_DENIED, (ULONG)NTE_PERM },
    { ERROR_NOT_ENOUGH_MEMORY, (ULONG)NTE_NO_MEMORY },
    { ERROR_OUTOFMEMORY, (ULONG)NTE_NO_MEMORY },
    { ERROR_INVALID_PARAMETER, (ULONG)NTE_INVALID_PARAMETER },
    { ERROR_DISK_FULL, (ULONG)HRESULT_FROM_WIN32(ERROR_DISK_FULL) },
    { ERROR_INSUFFICIENT_BUFFER, (ULONG)NTE_BUFFER_TOO_SMALL },
    { ERROR_ALREADY_EXISTS, (ULONG)NTE_EXISTS },
    { ERROR_ARITHMETIC_OVERFLOW, (ULONG)HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW) },
    { ERROR_INTERNAL_ERROR, (ULONG)NTE_INTERNAL_ERROR },
    { (ULONG)STATUS_INVALID_HANDLE, (ULONG)NTE_INVALID_HANDLE },
    { (ULONG)STATUS_INVALID_PARAMETER, (ULONG)NTE_INVALID_PARAMETER },
    { (ULONG)STATUS_NO_MEMORY, (ULONG)NTE_NO_MEMORY },
    { (ULONG)STATUS_BUFFER_TOO_SMALL, (ULONG)NTE_BUFFER_TOO_SMALL },
    { (ULONG)STATUS_INVALID_IMAGE_FORMAT, (ULONG)NTE_PROVIDER_DLL_FAIL },
    { (ULONG)STATUS_INSUFFICIENT_RESOURCES, (ULONG)NTE_NO_MEMORY },
    { (ULONG)STATUS_NOT_SUPPORTED, (ULONG)NTE_NOT_SUPPORTED },
    { (ULONG)STATUS_INTERNAL_ERROR, (ULONG)NTE_INTERNAL_ERROR },
    { (ULONG)STATUS_DLL_NOT_FOUND, (ULONG)NTE_PROV_DLL_NOT_FOUND },
    { (ULONG)STATUS_ENTRYPOINT_NOT_FOUND, (ULONG)NTE_PROVIDER_DLL_FAIL },
    { (ULONG)STATUS_DLL_INIT_FAILED, (ULONG)NTE_PROVIDER_DLL_FAIL },
    { (ULONG)STATUS_INVALID_SIGNATURE, (ULONG)NTE_BAD_SIGNATURE },
};

/* RPC RUNTIME HOOKS ********************************************************/

void __RPC_FAR * __RPC_USER
MIDL_user_allocate(SIZE_T Length)
{
    return NkpAlloc(Length);
}

void __RPC_USER
MIDL_user_free(void __RPC_FAR *Buffer)
{
    NkpFree(Buffer);
}

/* HELPERS ******************************************************************/

/**
 * @brief Converts an RPC exception code to the HRESULT a caller sees.
 */
static
SECURITY_STATUS
NkpRpcFailure(
    _In_ LONG Code)
{
    if (Code == 0)
        return ERROR_SUCCESS;
    if (Code > 0)
        return HRESULT_FROM_WIN32(Code);
    if ((((ULONG)Code >> 16) & 0x1FFF) == FACILITY_RPC)
        return Code;
    return Code | FACILITY_NT_BIT;
}

static
SECURITY_STATUS
NkpNormalizeStatus(
    _In_ LONG Status)
{
    ULONG Facility = ((ULONG)Status >> 16) & 0x1FFF;
    ULONG Index;

    if (Facility == FACILITY_SECURITY || Facility == FACILITY_SCARD)
        return Status;

    for (Index = 0; Index < ARRAYSIZE(NkpStatusMap); Index++)
    {
        if (NkpStatusMap[Index].From == (ULONG)Status)
            return (SECURITY_STATUS)NkpStatusMap[Index].To;
    }

    return Status;
}

static
PRTL_CRITICAL_SECTION
NkpGetClientLock(VOID)
{
    PRTL_CRITICAL_SECTION Lock;

    if (NkpClientLock)
        return NkpClientLock;

    Lock = NkpAlloc(sizeof(*Lock));
    if (!Lock)
        return NULL;

    if (!NT_SUCCESS(RtlInitializeCriticalSection(Lock)))
    {
        NkpFree(Lock);
        return NULL;
    }

    if (InterlockedCompareExchangePointer((PVOID *)&NkpClientLock, Lock, NULL) != NULL)
    {
        RtlDeleteCriticalSection(Lock);
        NkpFree(Lock);
    }

    return NkpClientLock;
}

/**
 * @brief Returns the server id held in a client handle box.
 */
static
ULONGLONG
NkpServerId(
    _In_opt_ ULONG_PTR Handle)
{
    return Handle ? *(ULONGLONG *)Handle : 0;
}

/**
 * @brief Builds the RPC form of a parameter list. Buffer data is not copied.
 */
static
KEYISO_BUFFER_DESC *
NkpWrapBufferDesc(
    _In_ NCryptBufferDesc *Source)
{
    KEYISO_BUFFER_DESC *Desc;
    KEYISO_BUFFER *Buffers;
    ULONG Index;

    Buffers = NkpAlloc(Source->cBuffers * sizeof(*Buffers));
    if (!Buffers)
        return NULL;

    for (Index = 0; Index < Source->cBuffers; Index++)
    {
        Buffers[Index].Size = Source->pBuffers[Index].cbBuffer;
        Buffers[Index].Type = Source->pBuffers[Index].BufferType;
        Buffers[Index].Data = Source->pBuffers[Index].pvBuffer;
    }

    Desc = NkpAlloc(sizeof(*Desc));
    if (!Desc)
    {
        NkpFree(Buffers);
        return NULL;
    }

    Desc->Version = Source->ulVersion;
    Desc->Count = Source->cBuffers;
    Desc->Buffers = Buffers;
    return Desc;
}

static
VOID
NkpFreeWrappedBufferDesc(
    _In_opt_ KEYISO_BUFFER_DESC *Desc)
{
    if (!Desc)
        return;

    NkpFree(Desc->Buffers);
    NkpFree(Desc);
}

/**
 * @brief Picks the wire padding type from the padding flag. The padding
 * structure itself is sent as is, its layout matches the wire form.
 */
static
SECURITY_STATUS
NkpPackPadding(
    _In_opt_ PVOID PaddingInfo,
    _In_ DWORD Flags,
    _Out_ KEYISO_PADDING_INFO *Wire,
    _Out_ KEYISO_PADDING_INFO **WirePtr)
{
    RtlZeroMemory(Wire, sizeof(*Wire));
    *WirePtr = NULL;

    if (!PaddingInfo)
        return ERROR_SUCCESS;

    if (Flags & NCRYPT_NO_PADDING_FLAG)
    {
        Wire->Type = KEYISO_PADDING_NONE;
        *WirePtr = Wire;
        return ERROR_SUCCESS;
    }

    if (Flags & NCRYPT_PAD_PKCS1_FLAG)
    {
        Wire->Type = KEYISO_PADDING_PKCS1;
    }
    else if (Flags & NCRYPT_PAD_OAEP_FLAG)
    {
        if (Flags & NCRYPT_PAD_PSS_FLAG)
            return NTE_BAD_FLAGS;
        Wire->Type = KEYISO_PADDING_OAEP;
    }
    else if (Flags & NCRYPT_PAD_PSS_FLAG)
    {
        Wire->Type = KEYISO_PADDING_PSS;
    }
    else if (Flags & NKP_PAD_PQDSA_FLAG)
    {
        Wire->Type = KEYISO_PADDING_PQDSA;
    }
    else
    {
        return NTE_BAD_FLAGS;
    }

    Wire->Data.Pkcs1 = PaddingInfo;
    *WirePtr = Wire;
    return ERROR_SUCCESS;
}

/**
 * @brief Flattens an NCRYPT_CIPHER_PADDING_INFO into its wire form.
 */
static
SECURITY_STATUS
NkpPackCipherPadding(
    _In_opt_ NCRYPT_CIPHER_PADDING_INFO *Padding,
    _Out_ KEYISO_CIPHER_PADDING *Wire)
{
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO *AuthInfo;

    if (!Padding || Padding->cbSize < sizeof(*Padding))
        return NTE_INVALID_PARAMETER;

    if (Padding->pbOtherInfo && Padding->cbOtherInfo != KEYISO_CIPHER_INFO_SIZE)
        return NTE_INVALID_PARAMETER;

    RtlZeroMemory(Wire, sizeof(*Wire));
    Wire->Flags = Padding->dwFlags;
    if (Padding->cbIV)
    {
        Wire->Iv = Padding->pbIV;
        Wire->IvSize = Padding->cbIV;
    }

    if (Padding->cbOtherInfo)
    {
        AuthInfo = (BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO *)Padding->pbOtherInfo;

        Wire->OtherInfoSize = Padding->cbOtherInfo;
        Wire->OtherInfo.NonceSize = AuthInfo->cbNonce;
        Wire->OtherInfo.Nonce = AuthInfo->pbNonce;
        Wire->OtherInfo.AuthDataSize = AuthInfo->cbAuthData;
        Wire->OtherInfo.AuthData = AuthInfo->pbAuthData;
        Wire->OtherInfo.TagSize = AuthInfo->cbTag;
        Wire->OtherInfo.Tag = AuthInfo->pbTag;
        Wire->OtherInfo.MacContextSize = AuthInfo->cbMacContext;
        Wire->OtherInfo.MacContext = AuthInfo->pbMacContext;
        Wire->OtherInfo.AadSize = AuthInfo->cbAAD;
        Wire->OtherInfo.DataSize = AuthInfo->cbData;
        Wire->OtherInfo.Flags = AuthInfo->dwFlags;
    }

    return ERROR_SUCCESS;
}

/* BINDING ******************************************************************/

static
BOOLEAN
NkpIsTransientBindFailure(
    _In_ RPC_STATUS Status)
{
    return Status == RPC_S_NO_ENDPOINT_FOUND ||
           Status == RPC_S_UNKNOWN_IF ||
           Status == RPC_S_SERVER_UNAVAILABLE ||
           Status == EPT_S_NOT_REGISTERED;
}

/**
 * @brief Creates an ncalrpc binding to the service. Without an endpoint the
 * endpoint mapper resolves it on the first call.
 */
static
RPC_STATUS
NkpCreateBinding(
    _In_opt_ PCWSTR Endpoint,
    _Out_ RPC_BINDING_HANDLE *Binding)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    RPC_BINDING_HANDLE_TEMPLATE_V1_W Template;
    RPC_BINDING_HANDLE_SECURITY_V1_W Security;
    RPC_BINDING_HANDLE_OPTIONS_V1 Options;
    NKP_SECURITY_QOS Qos;
    UCHAR SystemSidBuffer[SECURITY_MAX_SID_SIZE];
    PSID SystemSid = (PSID)SystemSidBuffer;
    RPC_STATUS Status;

    *Binding = NULL;

    RtlZeroMemory(&Template, sizeof(Template));
    Template.Version = 1;
    Template.ProtocolSequence = RPC_PROTSEQ_LRPC;
    Template.StringEndpoint = (unsigned short *)Endpoint;

    /* The server must be running as LocalSystem */
    RtlInitializeSid(SystemSid, &NtAuthority, 1);
    *RtlSubAuthoritySid(SystemSid, 0) = SECURITY_LOCAL_SYSTEM_RID;

    RtlZeroMemory(&Qos, sizeof(Qos));
    Qos.Version = 4;
    Qos.Capabilities = RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH;
    Qos.IdentityTracking = RPC_C_QOS_IDENTITY_DYNAMIC;
    Qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    Qos.Sid = SystemSid;

    RtlZeroMemory(&Security, sizeof(Security));
    Security.Version = 1;
    Security.AuthnLevel = RPC_C_AUTHN_LEVEL_PKT_PRIVACY;
    Security.AuthnSvc = RPC_C_AUTHN_WINNT;
    Security.SecurityQos = (RPC_SECURITY_QOS *)&Qos;

    RtlZeroMemory(&Options, sizeof(Options));
    Options.Version = 1;
    Options.ComTimeout = RPC_C_BINDING_DEFAULT_TIMEOUT;

    Status = RpcBindingCreateW(&Template, &Security, &Options, Binding);
    if (Status != RPC_S_OK)
    {
        /* Local RPC needs no authentication; go on without it if the package is missing */
        WARN("Secure KeyIso binding failed (%lu), binding without authentication\n", Status);
        Status = RpcBindingCreateW(&Template, NULL, &Options, Binding);
    }

    if (Status == RPC_S_OK)
    {
        Status = RpcBindingBind(NULL, *Binding, KeyIso_v2_0_c_ifspec);
        if (Status != RPC_S_OK)
            RpcBindingFree(Binding);
    }

    return Status;
}

static
SECURITY_STATUS
NkpCreateContext(
    _In_ RPC_BINDING_HANDLE Binding,
    _Out_ KEYISO_CONTEXT_HANDLE *Context)
{
    SECURITY_STATUS Status;

    *Context = NULL;

    RpcTryExcept
    {
        Status = KeyIsoSrvCreateContext(Binding, Context);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

/**
 * @brief Connects to the service and opens a client context.
 */
static
SECURITY_STATUS
NkpConnect(
    _In_opt_ PCWSTR Endpoint,
    _Out_ RPC_BINDING_HANDLE *BindingOut,
    _Out_ KEYISO_CONTEXT_HANDLE *ContextOut)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS RpcStatus;
    SECURITY_STATUS Status;
    ULONG Attempt;

    *BindingOut = NULL;
    *ContextOut = NULL;

    for (Attempt = 0; ; Attempt++)
    {
        RpcStatus = NkpCreateBinding(Endpoint, &Binding);
        if (RpcStatus == RPC_S_OK)
            break;

        if (Attempt >= NKP_KEYISO_BIND_RETRIES || !NkpIsTransientBindFailure(RpcStatus))
            return HRESULT_FROM_WIN32(RpcStatus);
    }

    Status = NkpCreateContext(Binding, ContextOut);
    if (Status != ERROR_SUCCESS)
    {
        RpcBindingUnbind(Binding);
        RpcBindingFree(&Binding);
        return Status;
    }

    *BindingOut = Binding;
    return ERROR_SUCCESS;
}

/**
 * @brief Binds to the service once per process.
 */
static
SECURITY_STATUS
NkpEnsureBound(VOID)
{
    PRTL_CRITICAL_SECTION Lock;
    SECURITY_STATUS Status = ERROR_SUCCESS;

    if (NkpKeyIsoBound)
        return ERROR_SUCCESS;

    Lock = NkpGetClientLock();
    if (!Lock)
        return NTE_NO_MEMORY;

    RtlEnterCriticalSection(Lock);
    if (!NkpKeyIsoBound)
    {
        Status = NkpConnect(NULL, &NkpKeyIsoBinding, &NkpKeyIsoContext);

        /* Endpoint mapper could not find the service; try its fixed endpoint */
        if (Status == HRESULT_FROM_WIN32(RPC_S_NO_ENDPOINT_FOUND) ||
            Status == HRESULT_FROM_WIN32(RPC_S_UNKNOWN_IF) ||
            Status == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
            Status == HRESULT_FROM_WIN32(EPT_S_NOT_REGISTERED))
        {
            WARN("KeyIso not resolved through the endpoint mapper (0x%08lx)\n", Status);
            Status = NkpConnect(NKP_KEYISO_FIXED_ENDPOINT, &NkpKeyIsoBinding, &NkpKeyIsoContext);
        }

        if (Status == ERROR_SUCCESS)
            NkpKeyIsoBound = TRUE;
        else
            ERR("Cannot reach the KeyIso service (0x%08lx)\n", Status);
    }
    RtlLeaveCriticalSection(Lock);

    return Status;
}

/* PROVIDER *****************************************************************/

static
SECURITY_STATUS
WINAPI
NkpCliOpenProvider(
    _Out_ NCRYPT_PROV_HANDLE *phProvider,
    _In_ LPCWSTR pszProviderName,
    _In_ DWORD dwFlags)
{
    ULONGLONG *Box;
    SECURITY_STATUS Status;

    Status = NkpEnsureBound();
    if (Status != ERROR_SUCCESS)
        return Status;

    Box = NkpAlloc(sizeof(*Box));
    if (!Box)
        return NTE_NO_MEMORY;

    RpcTryExcept
    {
        Status = KeyIsoSrvOpenStorageProvider(NkpKeyIsoBinding, NkpKeyIsoContext, Box, (wchar_t *)pszProviderName, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
    {
        *phProvider = (NCRYPT_PROV_HANDLE)Box;
        return Status;
    }

    NkpFree(Box);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliFreeProvider(
    _In_ NCRYPT_PROV_HANDLE hProvider)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvFreeProvider(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider));
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
        NkpFree((PVOID)hProvider);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliIsAlgSupported(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszAlgId,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvIsAlgSupported(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), (wchar_t *)pszAlgId, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

/**
 * @brief Enumerates algorithms and returns them in one block freeable with FreeBuffer.
 */
static
SECURITY_STATUS
WINAPI
NkpCliEnumAlgorithms(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ DWORD dwAlgClass,
    _Out_ DWORD *pdwAlgCount,
    _Outptr_result_buffer_(*pdwAlgCount) NCryptAlgorithmName **ppAlgList,
    _In_ DWORD dwFlags)
{
    KEYISO_ALGORITHM_NAME *List = NULL;
    NCryptAlgorithmName *Block;
    SIZE_T Bytes;
    SIZE_T Chars;
    PWSTR Strings;
    SECURITY_STATUS Status;
    DWORD Index;

    *ppAlgList = NULL;
    *pdwAlgCount = 0;

    RpcTryExcept
    {
        Status = KeyIsoSrvEnumAlgorithms(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), dwAlgClass, pdwAlgCount, &List, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status < 0)
        goto Done;

    /* One block: the array first, then every name */
    Bytes = (SIZE_T)*pdwAlgCount * sizeof(*Block);
    for (Index = 0; Index < *pdwAlgCount; Index++)
    {
        if (!List[Index].Name)
            continue;

        Chars = wcsnlen(List[Index].Name, NKP_MAX_ALG_NAME_CHARS);
        if (Chars == NKP_MAX_ALG_NAME_CHARS)
        {
            Status = E_INVALIDARG;
            goto Done;
        }
        Bytes += (Chars + 1) * sizeof(WCHAR);
    }

    Block = NkpAlloc(Bytes);
    if (!Block)
    {
        Status = ERROR_OUTOFMEMORY;
        goto Done;
    }

    Strings = (PWSTR)&Block[*pdwAlgCount];
    for (Index = 0; Index < *pdwAlgCount; Index++)
    {
        Block[Index].pszName = NULL;
        Block[Index].dwClass = List[Index].Class;
        Block[Index].dwAlgOperations = List[Index].Operations;
        Block[Index].dwFlags = List[Index].Flags;

        if (List[Index].Name)
        {
            Chars = wcslen(List[Index].Name);
            RtlCopyMemory(Strings, List[Index].Name, (Chars + 1) * sizeof(WCHAR));
            Block[Index].pszName = Strings;
            Strings += Chars + 1;
        }
    }

    *ppAlgList = Block;

Done:
    if (List)
    {
        for (Index = 0; Index < *pdwAlgCount; Index++)
            MIDL_user_free(List[Index].Name);
        MIDL_user_free(List);
    }
    return Status;
}

/**
 * @brief Returns the next key name. A new enumeration gets a small state box
 * that FreeBuffer recognizes and releases on the server.
 */
static
SECURITY_STATUS
WINAPI
NkpCliEnumKeys(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ LPCWSTR pszScope,
    _Outptr_ NCryptKeyName **ppKeyName,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PRTL_CRITICAL_SECTION Lock;
    PNKP_ENUM_STATE_ENTRY Entry = NULL;
    ULONGLONG *Box = *ppEnumState;
    ULONGLONG *NewBox = NULL;
    KEYISO_KEY_NAME *Name = NULL;
    NCryptKeyName *Block;
    SIZE_T NameBytes;
    SIZE_T AlgBytes;
    PWSTR Strings;
    SECURITY_STATUS Status;

    *ppKeyName = NULL;

    if (!Box)
    {
        NewBox = NkpAlloc(sizeof(*NewBox));
        Entry = NkpAlloc(sizeof(*Entry));
        if (!NewBox || !Entry)
        {
            Status = NTE_NO_MEMORY;
            goto Done;
        }
        *NewBox = 0;
        Box = NewBox;
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvEnumKeys(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), (wchar_t *)pszScope, &Name, Box, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status != ERROR_SUCCESS)
        goto Done;

    if (NewBox)
    {
        Lock = NkpGetClientLock();
        if (Lock)
        {
            Entry->Box = NewBox;
            RtlEnterCriticalSection(Lock);
            InsertTailList(&NkpEnumStates, &Entry->Link);
            RtlLeaveCriticalSection(Lock);
            Entry = NULL;
        }
        *ppEnumState = NewBox;
        NewBox = NULL;
    }

    if (!Name || !Name->Name || !Name->AlgId)
    {
        Status = NTE_INTERNAL_ERROR;
        goto Done;
    }

    /* One block: the structure, then the key name and the algorithm id */
    NameBytes = wcslen(Name->Name) * sizeof(WCHAR);
    AlgBytes = wcslen(Name->AlgId) * sizeof(WCHAR);
    Block = NkpAlloc(sizeof(*Block) + NameBytes + AlgBytes + 2 * sizeof(WCHAR));
    if (!Block)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }

    Strings = (PWSTR)(Block + 1);
    Block->pszName = Strings;
    RtlCopyMemory(Strings, Name->Name, NameBytes);
    Strings[NameBytes / sizeof(WCHAR)] = UNICODE_NULL;

    Strings += NameBytes / sizeof(WCHAR) + 1;
    Block->pszAlgid = Strings;
    RtlCopyMemory(Strings, Name->AlgId, AlgBytes);
    Strings[AlgBytes / sizeof(WCHAR)] = UNICODE_NULL;

    Block->dwLegacyKeySpec = Name->LegacyKeySpec;
    Block->dwFlags = Name->Flags;
    *ppKeyName = Block;

Done:
    if (Name)
    {
        MIDL_user_free(Name->Name);
        MIDL_user_free(Name->AlgId);
        MIDL_user_free(Name);
    }
    NkpFree(NewBox);
    NkpFree(Entry);
    return Status;
}

/**
 * @brief Frees a buffer this table returned. Enumeration states also release
 * their server side state.
 */
static
SECURITY_STATUS
WINAPI
NkpCliFreeBuffer(
    _Pre_notnull_ PVOID pvInput)
{
    PRTL_CRITICAL_SECTION Lock = NkpGetClientLock();
    PNKP_ENUM_STATE_ENTRY Found = NULL;
    PLIST_ENTRY Link;
    SECURITY_STATUS Status = ERROR_SUCCESS;

    if (Lock)
    {
        RtlEnterCriticalSection(Lock);
        for (Link = NkpEnumStates.Flink; Link != &NkpEnumStates; Link = Link->Flink)
        {
            PNKP_ENUM_STATE_ENTRY Entry = CONTAINING_RECORD(Link, NKP_ENUM_STATE_ENTRY, Link);

            if (Entry->Box == pvInput)
            {
                RemoveEntryList(&Entry->Link);
                Found = Entry;
                break;
            }
        }
        RtlLeaveCriticalSection(Lock);
    }

    if (Found)
    {
        RpcTryExcept
        {
            Status = KeyIsoSrvFreeBuffer(NkpKeyIsoBinding, NkpKeyIsoContext, *(ULONGLONG *)pvInput);
        }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
        {
            Status = NkpRpcFailure(RpcExceptionCode());
        }
        RpcEndExcept;

        NkpFree(Found);
    }

    if (Status >= 0)
        NkpFree(pvInput);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliGetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszProperty,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvGetProviderProperty(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), (wchar_t *)pszProperty, pbOutput, cbOutput, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliSetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszProperty,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvSetProviderProperty(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), (wchar_t *)pszProperty, pbInput, cbInput, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliNotifyChangeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ HANDLE *phEvent,
    _In_ DWORD dwFlags)
{
    ULONGLONG Event;
    SECURITY_STATUS Status;

    if (dwFlags & NCRYPT_REGISTER_NOTIFY_FLAG)
        Event = (ULONGLONG)-1;
    else
        Event = (ULONGLONG)(ULONG_PTR)*phEvent;

    /* The service drops its copy of the event, the caller's handle goes here */
    if (dwFlags & NCRYPT_UNREGISTER_NOTIFY_FLAG)
        NtClose(*phEvent);

    RpcTryExcept
    {
        Status = KeyIsoSrvNotifyChangeKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), &Event, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status < 0)
    {
        if ((dwFlags & NCRYPT_REGISTER_NOTIFY_FLAG) && Event != (ULONGLONG)-1)
            NtClose((HANDLE)(ULONG_PTR)Event);
    }
    else if (dwFlags & (NCRYPT_REGISTER_NOTIFY_FLAG | NCRYPT_UNREGISTER_NOTIFY_FLAG))
    {
        *phEvent = (HANDLE)(ULONG_PTR)Event;
    }

    return Status;
}

/* KEYS *********************************************************************/

static
SECURITY_STATUS
WINAPI
NkpCliOpenKey(
    _Inout_ NCRYPT_PROV_HANDLE hProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszKeyName,
    _In_opt_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    ULONGLONG *Box;
    SECURITY_STATUS Status;

    Box = NkpAlloc(sizeof(*Box));
    if (!Box)
        return NTE_NO_MEMORY;

    RpcTryExcept
    {
        Status = KeyIsoSrvOpenKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), Box, (wchar_t *)pszKeyName, dwLegacyKeySpec, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
    {
        *phKey = (NCRYPT_KEY_HANDLE)Box;
        return ERROR_SUCCESS;
    }

    NkpFree(Box);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliCreatePersistedKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszAlgId,
    _In_opt_ LPCWSTR pszKeyName,
    _In_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    ULONGLONG *Box;
    SECURITY_STATUS Status;

    Box = NkpAlloc(sizeof(*Box));
    if (!Box)
        return NTE_NO_MEMORY;

    RpcTryExcept
    {
        Status = KeyIsoSrvCreatePersistedKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), Box, (wchar_t *)pszAlgId, (wchar_t *)pszKeyName, dwLegacyKeySpec, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
    {
        *phKey = (NCRYPT_KEY_HANDLE)Box;
        return Status;
    }

    NkpFree(Box);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliGetKeyProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvGetKeyProperty(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), (wchar_t *)pszProperty, pbOutput, cbOutput, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliSetKeyProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvSetKeyProperty(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), (wchar_t *)pszProperty, pbInput, cbInput, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliFinalizeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvFinalizeKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliDeleteKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvDeleteKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
        NkpFree((PVOID)hKey);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliFreeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvFreeKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey));
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
        NkpFree((PVOID)hKey);
    return Status;
}

/* ENCRYPTION AND SIGNATURES ************************************************/

static
SECURITY_STATUS
WINAPI
NkpCliEncrypt(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_opt_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_opt_ VOID *pPaddingInfo,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    KEYISO_CIPHER_PADDING CipherPadding;
    KEYISO_PADDING_INFO Padding;
    KEYISO_PADDING_INFO *PaddingPtr;
    SECURITY_STATUS Status;

    if (dwFlags & NCRYPT_PAD_CIPHER_FLAG)
    {
        Status = NkpPackCipherPadding(pPaddingInfo, &CipherPadding);
        if (Status != ERROR_SUCCESS)
            return Status;

        RpcTryExcept
        {
            Status = KeyIsoSrvCipherEncrypt(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), pbInput, cbInput, &CipherPadding, pbOutput, cbOutput, pcbResult, dwFlags);
        }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
        {
            Status = NkpRpcFailure(RpcExceptionCode());
        }
        RpcEndExcept;

        return Status;
    }

    Status = NkpPackPadding(pPaddingInfo, dwFlags, &Padding, &PaddingPtr);
    if (Status != ERROR_SUCCESS)
        return Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvEncrypt(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), pbInput, cbInput, PaddingPtr, pbOutput, cbOutput, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliDecrypt(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_opt_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_opt_ VOID *pPaddingInfo,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    KEYISO_CIPHER_PADDING CipherPadding;
    KEYISO_PADDING_INFO Padding;
    KEYISO_PADDING_INFO *PaddingPtr;
    SECURITY_STATUS Status;

    if (dwFlags & NCRYPT_PAD_CIPHER_FLAG)
    {
        Status = NkpPackCipherPadding(pPaddingInfo, &CipherPadding);
        if (Status != ERROR_SUCCESS)
            return Status;

        RpcTryExcept
        {
            Status = KeyIsoSrvCipherDecrypt(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), pbInput, cbInput, &CipherPadding, pbOutput, cbOutput, pcbResult, dwFlags);
        }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
        {
            Status = NkpRpcFailure(RpcExceptionCode());
        }
        RpcEndExcept;

        return Status;
    }

    Status = NkpPackPadding(pPaddingInfo, dwFlags, &Padding, &PaddingPtr);
    if (Status != ERROR_SUCCESS)
        return Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvDecrypt(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), pbInput, cbInput, PaddingPtr, pbOutput, cbOutput, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliSignHash(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ VOID *pPaddingInfo,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    KEYISO_PADDING_INFO Padding;
    KEYISO_PADDING_INFO *PaddingPtr;
    SECURITY_STATUS Status;

    Status = NkpPackPadding(pPaddingInfo, dwFlags, &Padding, &PaddingPtr);
    if (Status != ERROR_SUCCESS)
        return Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvSignHash(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), PaddingPtr, pbHashValue, cbHashValue, pbSignature, cbSignature, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliVerifySignature(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ VOID *pPaddingInfo,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _In_ DWORD dwFlags)
{
    KEYISO_PADDING_INFO Padding;
    KEYISO_PADDING_INFO *PaddingPtr;
    SECURITY_STATUS Status;

    Status = NkpPackPadding(pPaddingInfo, dwFlags, &Padding, &PaddingPtr);
    if (Status != ERROR_SUCCESS)
        return Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvVerifySignature(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), PaddingPtr, pbHashValue, cbHashValue, pbSignature, cbSignature, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

/* IMPORT AND EXPORT ********************************************************/

static
SECURITY_STATUS
WINAPI
NkpCliImportKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hImportKey,
    _In_ LPCWSTR pszBlobType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_reads_bytes_(cbData) PBYTE pbData,
    _In_ DWORD cbData,
    _In_ DWORD dwFlags)
{
    KEYISO_BUFFER_DESC *Params = NULL;
    ULONGLONG *Box;
    SECURITY_STATUS Status;

    Box = NkpAlloc(sizeof(*Box));
    if (!Box)
        return NTE_NO_MEMORY;

    if (pParameterList)
    {
        Params = NkpWrapBufferDesc(pParameterList);
        if (!Params)
        {
            NkpFree(Box);
            return STATUS_NO_MEMORY;
        }
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvImportKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hImportKey), (wchar_t *)pszBlobType, Params, Box, pbData, cbData, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    NkpFreeWrappedBufferDesc(Params);

    if (Status >= 0)
    {
        *phKey = (NCRYPT_KEY_HANDLE)Box;
        return Status;
    }

    NkpFree(Box);
    return Status;
}

/**
 * @brief Exports a key. The service encrypts the blob for this logon session,
 * so it travels through a buffer rounded up to 8 bytes and is decrypted here.
 */
static
SECURITY_STATUS
WINAPI
NkpCliExportKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ NCRYPT_KEY_HANDLE hExportKey,
    _In_ LPCWSTR pszBlobType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    KEYISO_BUFFER_DESC *Params = NULL;
    PBYTE Sealed = NULL;
    PBYTE Target = pbOutput;
    DWORD SealedSize = 0;
    DWORD TargetSize = cbOutput;
    SECURITY_STATUS Status;

    if (pParameterList)
    {
        Params = NkpWrapBufferDesc(pParameterList);
        if (!Params)
            return STATUS_NO_MEMORY;
    }

    if (cbOutput)
    {
        SealedSize = (cbOutput + 7) & ~7UL;
        Sealed = NkpAlloc(SealedSize);
        if (!Sealed)
        {
            NkpFreeWrappedBufferDesc(Params);
            return STATUS_NO_MEMORY;
        }
        Target = Sealed;
        TargetSize = SealedSize;
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvExportKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), NkpServerId(hExportKey), (wchar_t *)pszBlobType, Params, Target, TargetSize, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status == ERROR_SUCCESS && Sealed)
    {
        if (!NT_SUCCESS(RtlDecryptMemory(Sealed, SealedSize, RTL_ENCRYPT_OPTION_SAME_LOGON)))
            Status = NTE_INTERNAL_ERROR;
        else
            RtlCopyMemory(pbOutput, Sealed, min(*pcbResult, cbOutput));
    }

    if (Sealed)
    {
        SecureZeroMemory(Sealed, SealedSize);
        NkpFree(Sealed);
    }
    NkpFreeWrappedBufferDesc(Params);
    return Status;
}

/* SECRETS AND DERIVATION ***************************************************/

static
SECURITY_STATUS
WINAPI
NkpCliSecretAgreement(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivKey,
    _In_ NCRYPT_KEY_HANDLE hPubKey,
    _Out_ NCRYPT_SECRET_HANDLE *phAgreedSecret,
    _In_ DWORD dwFlags)
{
    ULONGLONG *Box;
    SECURITY_STATUS Status;

    Box = NkpAlloc(sizeof(*Box));
    if (!Box)
        return NTE_NO_MEMORY;

    RpcTryExcept
    {
        Status = KeyIsoSrvSecretAgreement(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hPrivKey), NkpServerId(hPubKey), Box, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
    {
        *phAgreedSecret = (NCRYPT_SECRET_HANDLE)Box;
        return Status;
    }

    NkpFree(Box);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliDeriveKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_SECRET_HANDLE hSharedSecret,
    _In_ LPCWSTR pwszKDF,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbDerivedKey, *pcbResult) PUCHAR pbDerivedKey,
    _In_ DWORD cbDerivedKey,
    _Out_ DWORD *pcbResult,
    _In_ ULONG dwFlags)
{
    KEYISO_BUFFER_DESC *Params = NULL;
    SECURITY_STATUS Status;

    if (pParameterList)
    {
        Params = NkpWrapBufferDesc(pParameterList);
        if (!Params)
            return NkpNormalizeStatus(NTE_NO_MEMORY);
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvDeriveKey(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hSharedSecret), (wchar_t *)pwszKDF, Params, pbDerivedKey, cbDerivedKey, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    NkpFreeWrappedBufferDesc(Params);
    return NkpNormalizeStatus(Status);
}

static
SECURITY_STATUS
WINAPI
NkpCliFreeSecret(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_SECRET_HANDLE hSharedSecret)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvFreeSecret(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hSharedSecret));
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
        NkpFree((PVOID)hSharedSecret);
    return NkpNormalizeStatus(Status);
}

static
SECURITY_STATUS
WINAPI
NkpCliKeyDerivation(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_(cbDerivedKey, *pcbResult) PUCHAR pbDerivedKey,
    _In_ DWORD cbDerivedKey,
    _Out_ DWORD *pcbResult,
    _In_ ULONG dwFlags)
{
    KEYISO_BUFFER_DESC *Params = NULL;
    SECURITY_STATUS Status;

    if (pParameterList)
    {
        Params = NkpWrapBufferDesc(pParameterList);
        if (!Params)
            return NkpNormalizeStatus(STATUS_NO_MEMORY);
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvKeyDerivation(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), Params, pbDerivedKey, cbDerivedKey, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    NkpFreeWrappedBufferDesc(Params);
    return NkpNormalizeStatus(Status);
}

/* CLAIMS AND ENCAPSULATION *************************************************/

/**
 * @brief Number of parameter buffers a claim type accepts.
 */
static
ULONG
NkpClaimParameterLimit(
    _In_ DWORD ClaimType)
{
    if (ClaimType == NKP_CLAIM_TYPE_ONE_PARAM)
        return 1;
    if (ClaimType == NKP_CLAIM_TYPE_FIVE_PARAMS)
        return 5;
    return 0;
}

static
SECURITY_STATUS
WINAPI
NkpCliCreateClaim(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hSubjectKey,
    _In_opt_ NCRYPT_KEY_HANDLE hAuthorityKey,
    _In_ DWORD dwClaimType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbClaimBlob, *pcbResult) PBYTE pbClaimBlob,
    _In_ DWORD cbClaimBlob,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    KEYISO_BUFFER_DESC *Params = NULL;
    SECURITY_STATUS Status;

    if (pParameterList)
    {
        if (pParameterList->cBuffers > NkpClaimParameterLimit(dwClaimType) || !pParameterList->pBuffers)
            return STATUS_INVALID_PARAMETER;

        Params = NkpWrapBufferDesc(pParameterList);
        if (!Params)
            return STATUS_NO_MEMORY;
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvCreateClaim(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hSubjectKey), NkpServerId(hAuthorityKey), dwClaimType, Params, pbClaimBlob, cbClaimBlob, pcbResult, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    NkpFreeWrappedBufferDesc(Params);
    return Status;
}

/**
 * @brief Verifies a claim. Output buffers are handed to the caller; only the
 * RPC array around them is released.
 */
static
SECURITY_STATUS
WINAPI
NkpCliVerifyClaim(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hSubjectKey,
    _In_opt_ NCRYPT_KEY_HANDLE hAuthorityKey,
    _In_ DWORD dwClaimType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _In_reads_bytes_(cbClaimBlob) PBYTE pbClaimBlob,
    _In_ DWORD cbClaimBlob,
    _Out_ NCryptBufferDesc *pOutput,
    _In_ DWORD dwFlags)
{
    KEYISO_BUFFER_DESC *Params = NULL;
    KEYISO_BUFFER_DESC Verified;
    NCryptBuffer *Buffers = NULL;
    SECURITY_STATUS Status;
    ULONG Index;

    RtlZeroMemory(&Verified, sizeof(Verified));

    if (pParameterList)
    {
        Params = NkpWrapBufferDesc(pParameterList);
        if (!Params)
            return STATUS_NO_MEMORY;
    }

    RpcTryExcept
    {
        Status = KeyIsoSrvVerifyClaim(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hSubjectKey), NkpServerId(hAuthorityKey), dwClaimType, Params, pbClaimBlob, cbClaimBlob, &Verified, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    if (Status >= 0)
    {
        RtlZeroMemory(pOutput, sizeof(*pOutput));
        if (Verified.Count)
        {
            Buffers = NkpAlloc(Verified.Count * sizeof(*Buffers));
            if (!Buffers)
            {
                Status = STATUS_NO_MEMORY;
                goto Done;
            }

            /* Data buffers move to the caller */
            for (Index = 0; Index < Verified.Count; Index++)
            {
                Buffers[Index].cbBuffer = Verified.Buffers[Index].Size;
                Buffers[Index].BufferType = Verified.Buffers[Index].Type;
                Buffers[Index].pvBuffer = Verified.Buffers[Index].Data;
                Verified.Buffers[Index].Data = NULL;
            }
        }

        pOutput->ulVersion = Verified.Version;
        pOutput->cBuffers = Verified.Count;
        pOutput->pBuffers = Buffers;
    }

Done:
    NkpFreeWrappedBufferDesc(Params);
    if (Verified.Buffers)
    {
        for (Index = 0; Index < Verified.Count; Index++)
            MIDL_user_free(Verified.Buffers[Index].Data);
        MIDL_user_free(Verified.Buffers);
    }
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliEncapsulate(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _Out_writes_bytes_to_opt_(cbSecretKey, *pcbSecretKey) PUCHAR pbSecretKey,
    _In_ ULONG cbSecretKey,
    _Out_ ULONG *pcbSecretKey,
    _Out_writes_bytes_to_opt_(cbCipherText, *pcbCipherText) PUCHAR pbCipherText,
    _In_ ULONG cbCipherText,
    _Out_ ULONG *pcbCipherText,
    _In_ ULONG dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvEncapsulate(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), pbSecretKey, cbSecretKey, pcbSecretKey, pbCipherText, cbCipherText, pcbCipherText, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpCliDecapsulate(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbCipherText) PUCHAR pbCipherText,
    _In_ ULONG cbCipherText,
    _Out_writes_bytes_to_opt_(cbSecretKey, *pcbSecretKey) PUCHAR pbSecretKey,
    _In_ ULONG cbSecretKey,
    _Out_ ULONG *pcbSecretKey,
    _In_ ULONG dwFlags)
{
    SECURITY_STATUS Status;

    RpcTryExcept
    {
        Status = KeyIsoSrvDecapsulate(NkpKeyIsoBinding, NkpKeyIsoContext, NkpServerId(hProvider), NkpServerId(hKey), pbCipherText, cbCipherText, pbSecretKey, cbSecretKey, pcbSecretKey, dwFlags);
    }
    RpcExcept(RpcExceptionFilter(RpcExceptionCode()))
    {
        Status = NkpRpcFailure(RpcExceptionCode());
    }
    RpcEndExcept;

    return Status;
}

/* TABLE ********************************************************************/

static const NCRYPT_KEY_STORAGE_FUNCTION_TABLE NkpIsolationClientTable =
{
    NCRYPT_KEY_STORAGE_INTERFACE_VERSION_4,
    NkpCliOpenProvider,
    NkpCliOpenKey,
    NkpCliCreatePersistedKey,
    NkpCliGetProviderProperty,
    NkpCliGetKeyProperty,
    NkpCliSetProviderProperty,
    NkpCliSetKeyProperty,
    NkpCliFinalizeKey,
    NkpCliDeleteKey,
    NkpCliFreeProvider,
    NkpCliFreeKey,
    NkpCliFreeBuffer,
    NkpCliEncrypt,
    NkpCliDecrypt,
    NkpCliIsAlgSupported,
    NkpCliEnumAlgorithms,
    NkpCliEnumKeys,
    NkpCliImportKey,
    NkpCliExportKey,
    NkpCliSignHash,
    NkpCliVerifySignature,
    NULL,
    NkpCliNotifyChangeKey,
    NkpCliSecretAgreement,
    NkpCliDeriveKey,
    NkpCliFreeSecret,
    NkpCliKeyDerivation,
    NkpCliCreateClaim,
    NkpCliVerifyClaim,
    NkpCliEncapsulate,
    NkpCliDecapsulate
};

/**
 * @brief Table whose handles live in the KeyIso service. Its handles and
 * buffers belong to this table only.
 */
const NCRYPT_KEY_STORAGE_FUNCTION_TABLE *
NkpGetIsolationClientTable(VOID)
{
    return &NkpIsolationClientTable;
}
