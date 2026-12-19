/*
 * PROJECT:     ReactOS CNG Key Isolation Service
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     KeyIso RPC entry points
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "keyiso.h"

WINE_DEFAULT_DEBUG_CHANNEL(keyiso);

/* Post quantum signature padding flag */
#define KIP_PAD_PQDSA_FLAG      0x00000020

/* Every padding selector bit the service understands */
#define KIP_PAD_SELECTOR_MASK   (NCRYPT_NO_PADDING_FLAG | NCRYPT_PAD_PKCS1_FLAG | NCRYPT_PAD_OAEP_FLAG | \
                                 NCRYPT_PAD_PSS_FLAG | KIP_PAD_PQDSA_FLAG)

/* Key property whose access needs SeSecurityPrivilege on the caller */
static const WCHAR KipSecurityDescrProperty[] = L"Security Descr";

/* HELPERS ******************************************************************/

/**
 * @brief Checks that the padding blob sent by the client matches the padding
 * flag, and leaves exactly one selector bit set in Flags.
 */
static
SECURITY_STATUS
KipValidatePadding(
    _In_opt_ KEYISO_PADDING_INFO *Padding,
    _Inout_ DWORD *Flags)
{
    ULONG Type;
    DWORD Selector;

    if (!Padding)
        return ERROR_SUCCESS;

    if (*Flags & NCRYPT_NO_PADDING_FLAG)
    {
        Type = KEYISO_PADDING_NONE;
        Selector = NCRYPT_NO_PADDING_FLAG;
    }
    else if (*Flags & NCRYPT_PAD_PKCS1_FLAG)
    {
        Type = KEYISO_PADDING_PKCS1;
        Selector = NCRYPT_PAD_PKCS1_FLAG;
    }
    else if (*Flags & NCRYPT_PAD_OAEP_FLAG)
    {
        if (*Flags & NCRYPT_PAD_PSS_FLAG)
            return NTE_INVALID_PARAMETER;
        Type = KEYISO_PADDING_OAEP;
        Selector = NCRYPT_PAD_OAEP_FLAG;
    }
    else if (*Flags & NCRYPT_PAD_PSS_FLAG)
    {
        Type = KEYISO_PADDING_PSS;
        Selector = NCRYPT_PAD_PSS_FLAG;
    }
    else if (*Flags & KIP_PAD_PQDSA_FLAG)
    {
        Type = KEYISO_PADDING_PQDSA;
        Selector = KIP_PAD_PQDSA_FLAG;
    }
    else
    {
        return NTE_INVALID_PARAMETER;
    }

    if (Padding->Type != Type)
        return NTE_INVALID_PARAMETER;

    *Flags = (*Flags & ~KIP_PAD_SELECTOR_MASK) | Selector;
    return ERROR_SUCCESS;
}

/**
 * @brief Returns the BCRYPT_*_PADDING_INFO shaped structure inside a padding blob.
 */
static
PVOID
KipPaddingData(
    _In_opt_ KEYISO_PADDING_INFO *Padding)
{
    if (!Padding || Padding->Type == KEYISO_PADDING_NONE)
        return NULL;
    return Padding->Data.Pkcs1;
}

/**
 * @brief Rebuilds an NCRYPT_CIPHER_PADDING_INFO from its wire form.
 */
static
SECURITY_STATUS
KipUnpackCipherPadding(
    _In_opt_ KEYISO_CIPHER_PADDING *Wire,
    _Out_ NCRYPT_CIPHER_PADDING_INFO *Padding,
    _Out_ BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO *AuthInfo)
{
    if (!Wire)
        return NTE_INVALID_PARAMETER;

    if (Wire->OtherInfoSize && Wire->OtherInfoSize != KEYISO_CIPHER_INFO_SIZE)
        return NTE_INVALID_PARAMETER;

    RtlZeroMemory(Padding, sizeof(*Padding));
    RtlZeroMemory(AuthInfo, sizeof(*AuthInfo));

    Padding->cbSize = sizeof(*Padding);
    Padding->dwFlags = Wire->Flags;
    if (Wire->IvSize)
    {
        Padding->pbIV = Wire->Iv;
        Padding->cbIV = Wire->IvSize;
    }

    if (Wire->OtherInfoSize)
    {
        AuthInfo->cbSize = sizeof(*AuthInfo);
        AuthInfo->dwInfoVersion = BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION;
        AuthInfo->pbNonce = Wire->OtherInfo.Nonce;
        AuthInfo->cbNonce = Wire->OtherInfo.NonceSize;
        AuthInfo->pbAuthData = Wire->OtherInfo.AuthData;
        AuthInfo->cbAuthData = Wire->OtherInfo.AuthDataSize;
        AuthInfo->pbTag = Wire->OtherInfo.Tag;
        AuthInfo->cbTag = Wire->OtherInfo.TagSize;
        AuthInfo->pbMacContext = Wire->OtherInfo.MacContext;
        AuthInfo->cbMacContext = Wire->OtherInfo.MacContextSize;
        AuthInfo->cbAAD = Wire->OtherInfo.AadSize;
        AuthInfo->cbData = Wire->OtherInfo.DataSize;
        AuthInfo->dwFlags = Wire->OtherInfo.Flags;

        Padding->pbOtherInfo = (PUCHAR)AuthInfo;
        Padding->cbOtherInfo = Wire->OtherInfoSize;
    }

    return ERROR_SUCCESS;
}

/**
 * @brief Enables or restores SeSecurityPrivilege on the impersonation token.
 * Enable stores the previous state in *Saved; restore consumes it.
 */
static
VOID
KipAdjustSecurityPrivilege(
    _In_ BOOLEAN Enable,
    _Inout_ PTOKEN_PRIVILEGES *Saved)
{
    TOKEN_PRIVILEGES NewState;
    PTOKEN_PRIVILEGES Previous;
    HANDLE Token;
    DWORD Length;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, TRUE, &Token))
        return;

    if (!Enable)
    {
        if (*Saved)
        {
            AdjustTokenPrivileges(Token, FALSE, *Saved, 0, NULL, NULL);
            KipFree(*Saved);
            *Saved = NULL;
        }
        CloseHandle(Token);
        return;
    }

    NewState.PrivilegeCount = 1;
    NewState.Privileges[0].Luid.LowPart = SE_SECURITY_PRIVILEGE;
    NewState.Privileges[0].Luid.HighPart = 0;
    NewState.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    Length = sizeof(TOKEN_PRIVILEGES);
    Previous = KipAlloc(Length);
    if (Previous &&
        !AdjustTokenPrivileges(Token, FALSE, &NewState, Length, Previous, &Length) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        KipFree(Previous);
        Previous = KipAlloc(Length);
        if (Previous && !AdjustTokenPrivileges(Token, FALSE, &NewState, Length, Previous, &Length))
        {
            KipFree(Previous);
            Previous = NULL;
        }
    }

    *Saved = Previous;
    CloseHandle(Token);
}

static
BOOLEAN
KipIsSecurityDescrProperty(
    _In_opt_ LPCWSTR Property)
{
    return Property && !wcscmp(Property, KipSecurityDescrProperty);
}

/* CONTEXT ******************************************************************/

LONG
__stdcall
KeyIsoSrvCreateContext(
    _In_ handle_t Binding,
    _Out_ KEYISO_CONTEXT_HANDLE *Context)
{
    SECURITY_STATUS Status;

    if (!Context)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Context = NULL;
    Status = KipCreateContext(Binding, (PKIP_CONTEXT *)Context);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvReleaseContext(
    _In_ handle_t Binding,
    _Inout_ KEYISO_CONTEXT_HANDLE *Context)
{
    if (!Context)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    KipRundownContext(*Context);
    *Context = NULL;

    RpcRevertToSelf();
    return ERROR_SUCCESS;
}

void
__RPC_USER
KEYISO_CONTEXT_HANDLE_rundown(
    _In_ KEYISO_CONTEXT_HANDLE Context)
{
    KipRundownContext(Context);
}

/* PROVIDERS ****************************************************************/

LONG
__stdcall
KeyIsoSrvOpenStorageProvider(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _Out_ MIDL_uhyper *Provider,
    _In_ wchar_t *ProviderName,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Provider = (MIDL_uhyper)-1;
    if (!Context)
        Status = NTE_INVALID_HANDLE;
    else
        Status = KipOpenProvider(Context, ProviderName, Flags, Provider);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvIsAlgSupported(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ wchar_t *AlgId,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipIsAlgSupported(Context, Provider, AlgId, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvEnumAlgorithms(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ ULONG AlgOperations,
    _Inout_ ULONG *AlgCount,
    _Out_ KEYISO_ALGORITHM_NAME **AlgList,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!AlgCount || !AlgList)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *AlgCount = 0;
    Status = KipEnumAlgorithms(Context, Provider, AlgOperations, AlgCount, AlgList, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvEnumKeys(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_opt_ wchar_t *Scope,
    _Out_ KEYISO_KEY_NAME **KeyName,
    _Inout_ MIDL_uhyper *EnumState,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!KeyName || !EnumState)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipEnumKeys(Context, Provider, Scope, KeyName, EnumState, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvFreeBuffer(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Buffer)
{
    SECURITY_STATUS Status;

    if (!Buffer)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipFreeEnumBuffer(Context, Buffer);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvFreeProvider(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider)
{
    PKIP_CONTEXT Ctx = Context;
    SECURITY_STATUS Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = Ctx ? KipCloseObject(&Ctx->Providers, Provider) : NTE_INVALID_HANDLE;

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvFreeKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key)
{
    PKIP_CONTEXT Ctx = Context;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = Ctx ? KipCloseObject(&Ctx->Keys, Key) : NTE_INVALID_HANDLE;

    RpcRevertToSelf();
    return Status;
}

/* KEYS *********************************************************************/

LONG
__stdcall
KeyIsoSrvOpenKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _Out_ MIDL_uhyper *Key,
    _In_ wchar_t *KeyName,
    _In_ ULONG LegacyKeySpec,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Key = (MIDL_uhyper)-1;
    Status = KipOpenKey(Context, Provider, Key, KeyName, LegacyKeySpec, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvCreatePersistedKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _Out_ MIDL_uhyper *Key,
    _In_ wchar_t *AlgId,
    _In_opt_ wchar_t *KeyName,
    _In_ ULONG LegacyKeySpec,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Key = (MIDL_uhyper)-1;
    Status = KipCreatePersistedKey(Context, Provider, Key, AlgId, KeyName, LegacyKeySpec, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvGetProviderProperty(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ wchar_t *Property,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!Result)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipGetProviderProperty(Context, Provider, Property, Output, OutputSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvSetProviderProperty(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ wchar_t *Property,
    _In_reads_bytes_(InputSize) byte *Input,
    _In_ ULONG InputSize,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipSetProviderProperty(Context, Provider, Property, Input, InputSize, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvGetKeyProperty(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_ wchar_t *Property,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    PTOKEN_PRIVILEGES Saved = NULL;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    if (KipIsSecurityDescrProperty(Property))
        KipAdjustSecurityPrivilege(TRUE, &Saved);

    *Result = 0;
    Status = KipGetKeyProperty(Context, Key, Property, Output, OutputSize, Result, Flags);

    if (Saved)
        KipAdjustSecurityPrivilege(FALSE, &Saved);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvSetKeyProperty(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_ wchar_t *Property,
    _In_reads_bytes_opt_(InputSize) byte *Input,
    _In_ ULONG InputSize,
    _In_ ULONG Flags)
{
    PTOKEN_PRIVILEGES Saved = NULL;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    if (KipIsSecurityDescrProperty(Property))
        KipAdjustSecurityPrivilege(TRUE, &Saved);

    Status = KipSetKeyProperty(Context, Key, Property, Input, InputSize, Flags);

    if (Saved)
        KipAdjustSecurityPrivilege(FALSE, &Saved);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvFinalizeKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipFinalizeKey(Context, Key, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvDeleteKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipDeleteKey(Context, Key, Flags);

    RpcRevertToSelf();
    return Status;
}

/* ASYMMETRIC OPERATIONS ****************************************************/

LONG
__stdcall
KeyIsoSrvEncrypt(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_reads_bytes_(InputSize) byte *Input,
    _In_ ULONG InputSize,
    _In_opt_ KEYISO_PADDING_INFO *PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    /* Cipher padding has its own call */
    if (Flags & NCRYPT_PAD_CIPHER_FLAG)
        return NTE_BAD_FLAGS;

    Status = KipValidatePadding(PaddingInfo, &Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipEncrypt(Context, Key, Input, InputSize, KipPaddingData(PaddingInfo), Output, OutputSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvDecrypt(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_reads_bytes_(InputSize) byte *Input,
    _In_ ULONG InputSize,
    _In_opt_ KEYISO_PADDING_INFO *PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    if (Flags & NCRYPT_PAD_CIPHER_FLAG)
        return NTE_BAD_FLAGS;

    Status = KipValidatePadding(PaddingInfo, &Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipDecrypt(Context, Key, Input, InputSize, KipPaddingData(PaddingInfo), Output, OutputSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvCipherEncrypt(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_reads_bytes_(InputSize) byte *Input,
    _In_ ULONG InputSize,
    _In_opt_ KEYISO_CIPHER_PADDING *PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    NCRYPT_CIPHER_PADDING_INFO Padding;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO AuthInfo;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    Status = KipUnpackCipherPadding(PaddingInfo, &Padding, &AuthInfo);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipEncrypt(Context, Key, Input, InputSize, &Padding, Output, OutputSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvCipherDecrypt(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_reads_bytes_(InputSize) byte *Input,
    _In_ ULONG InputSize,
    _In_opt_ KEYISO_CIPHER_PADDING *PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    NCRYPT_CIPHER_PADDING_INFO Padding;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO AuthInfo;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    Status = KipUnpackCipherPadding(PaddingInfo, &Padding, &AuthInfo);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipDecrypt(Context, Key, Input, InputSize, &Padding, Output, OutputSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvSignHash(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_opt_ KEYISO_PADDING_INFO *PaddingInfo,
    _In_reads_bytes_(HashSize) byte *Hash,
    _In_ ULONG HashSize,
    _Out_writes_bytes_opt_(SignatureSize) byte *Signature,
    _In_ ULONG SignatureSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    Status = KipValidatePadding(PaddingInfo, &Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipSignHash(Context, Key, KipPaddingData(PaddingInfo), Hash, HashSize, Signature, SignatureSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvVerifySignature(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_opt_ KEYISO_PADDING_INFO *PaddingInfo,
    _In_reads_bytes_(HashSize) byte *Hash,
    _In_ ULONG HashSize,
    _In_reads_bytes_(SignatureSize) byte *Signature,
    _In_ ULONG SignatureSize,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    Status = KipValidatePadding(PaddingInfo, &Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipVerifySignature(Context, Key, KipPaddingData(PaddingInfo), Hash, HashSize, Signature, SignatureSize, Flags);

    RpcRevertToSelf();
    return Status;
}

/* IMPORT AND EXPORT ********************************************************/

LONG
__stdcall
KeyIsoSrvImportKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper ImportKey,
    _In_ wchar_t *BlobType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_ MIDL_uhyper *Key,
    _In_reads_bytes_(DataSize) byte *Data,
    _In_ ULONG DataSize,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Key = (MIDL_uhyper)-1;
    Status = KipImportKey(Context, Provider, ImportKey, BlobType, ParameterList, Key, Data, DataSize, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvExportKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_ MIDL_uhyper ExportKey,
    _In_ wchar_t *BlobType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(OutputSize) byte *Output,
    _In_ ULONG OutputSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipExportKey(Context, Key, ExportKey, BlobType, ParameterList, Output, OutputSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

/* NOTIFICATIONS AND SECRETS ************************************************/

LONG
__stdcall
KeyIsoSrvNotifyChangeKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _Inout_ MIDL_uhyper *Event,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    if (!Event)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipNotifyChangeKey(Context, Provider, Event, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvSecretAgreement(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper PrivateKey,
    _In_ MIDL_uhyper PublicKey,
    _Out_ MIDL_uhyper *Secret,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Secret)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Secret = (MIDL_uhyper)-1;
    Status = KipSecretAgreement(Context, PrivateKey, PublicKey, Secret, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvDeriveKey(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Secret,
    _In_ wchar_t *Kdf,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(DerivedKeySize) byte *DerivedKey,
    _In_ ULONG DerivedKeySize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Result)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    *Result = 0;
    Status = KipDeriveKey(Context, Secret, Kdf, ParameterList, DerivedKey, DerivedKeySize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvFreeSecret(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Secret)
{
    PKIP_CONTEXT Ctx = Context;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (!Secret)
        return NTE_INVALID_PARAMETER;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = Ctx ? KipCloseObject(&Ctx->Secrets, Secret) : NTE_INVALID_HANDLE;

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvKeyDerivation(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(DerivedKeySize) byte *DerivedKey,
    _In_ ULONG DerivedKeySize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipKeyDerivation(Context, Key, ParameterList, DerivedKey, DerivedKeySize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

/* CLAIMS AND ENCAPSULATION *************************************************/

LONG
__stdcall
KeyIsoSrvCreateClaim(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper SubjectKey,
    _In_ MIDL_uhyper AuthorityKey,
    _In_ ULONG ClaimType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(ClaimBlobSize) byte *ClaimBlob,
    _In_ ULONG ClaimBlobSize,
    _Out_ ULONG *Result,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipCreateClaim(Context, SubjectKey, AuthorityKey, ClaimType, ParameterList, ClaimBlob, ClaimBlobSize, Result, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvVerifyClaim(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper SubjectKey,
    _In_ MIDL_uhyper AuthorityKey,
    _In_ ULONG ClaimType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _In_reads_bytes_(ClaimBlobSize) byte *ClaimBlob,
    _In_ ULONG ClaimBlobSize,
    _Out_ KEYISO_BUFFER_DESC *Output,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipVerifyClaim(Context, SubjectKey, AuthorityKey, ClaimType, ParameterList, ClaimBlob, ClaimBlobSize, Output, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvEncapsulate(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _Out_writes_bytes_opt_(SecretKeySize) byte *SecretKey,
    _In_ ULONG SecretKeySize,
    _Out_ ULONG *SecretKeyResult,
    _Out_writes_bytes_opt_(CipherTextSize) byte *CipherText,
    _In_ ULONG CipherTextSize,
    _Out_ ULONG *CipherTextResult,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipEncapsulate(Context, Key, SecretKey, SecretKeySize, SecretKeyResult, CipherText, CipherTextSize, CipherTextResult, Flags);

    RpcRevertToSelf();
    return Status;
}

LONG
__stdcall
KeyIsoSrvDecapsulate(
    _In_ handle_t Binding,
    _In_ KEYISO_CONTEXT_HANDLE Context,
    _In_ MIDL_uhyper Provider,
    _In_ MIDL_uhyper Key,
    _In_reads_bytes_opt_(CipherTextSize) byte *CipherText,
    _In_ ULONG CipherTextSize,
    _Out_writes_bytes_opt_(SecretKeySize) byte *SecretKey,
    _In_ ULONG SecretKeySize,
    _Out_ ULONG *SecretKeyResult,
    _In_ ULONG Flags)
{
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(Provider);

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return NTE_FAIL;

    Status = KipDecapsulate(Context, Key, CipherText, CipherTextSize, SecretKey, SecretKeySize, SecretKeyResult, Flags);

    RpcRevertToSelf();
    return Status;
}
