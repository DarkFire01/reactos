/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Key schedules and record protection through the ncrypt SSL provider
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

#define SCHAN_GCM_EXPLICIT      8
#define SCHAN_GCM_TAG           16
#define SCHAN_AES_BLOCK         16
#define SCHAN_MAX_SESSION_HASH  64
#define SCHAN_ECC_BLOB_MAX      (sizeof(BCRYPT_ECCKEY_BLOB) + 2 * 66)
#define SCHAN_RSA_KX_MIN        512
#define SCHAN_RSA_KX_MAX        16384

typedef SECURITY_STATUS (WINAPI *SCHAN_OPEN_KSP)(NCRYPT_PROV_HANDLE *, LPCWSTR, DWORD);
typedef SECURITY_STATUS (WINAPI *SCHAN_IMPORT_KSP)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, LPCWSTR, NCryptBufferDesc *,
                                                   NCRYPT_KEY_HANDLE *, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SCHAN_FREE_KSP)(NCRYPT_HANDLE);

/* ncrypt.dll entry points, bound when the first context needs them */
typedef struct _SCHAN_SSL_API
{
    SslOpenProviderFn OpenProvider;
    SslFreeObjectFn FreeObject;
    SslCreateEphemeralKeyFn CreateEphemeralKey;
    SslExportKeyFn ExportKey;
    SslImportKeyFn ImportKey;
    SslGenerateMasterKeyFn GenerateMasterKey;
    SslGeneratePreMasterKeyFn GeneratePreMasterKey;
    SslImportMasterKeyFn ImportMasterKey;
    SslGenerateSessionKeysFn GenerateSessionKeys;
    SslEncryptPacketFn EncryptPacket;
    SslDecryptPacketFn DecryptPacket;
    SslComputeFinishedHashFn ComputeFinishedHash;
    SslCreateHandshakeHashFn CreateHandshakeHash;
    SslHashHandshakeFn HashHandshake;
    SslComputeSessionHashFn ComputeSessionHash;
    SslOpenPrivateKeyFn OpenPrivateKey;
    SslSignHashFn SignHash;
    SslExtractEarlyKeyFn ExtractEarlyKey;
    SslExtractHandshakeKeyFn ExtractHandshakeKey;
    SslExtractMasterKeyFn ExtractMasterKey;
    SslExpandTrafficKeysFn ExpandTrafficKeys;
    SslExpandWriteKeyFn ExpandWriteKey;
    SslExpandExporterMasterKeyFn ExpandExporterMasterKey;
    SslExpandResumptionMasterKeyFn ExpandResumptionMasterKey;
    SslExpandNextGenTrafficKeyFn ExpandNextGenTrafficKey;
    SslLookupCipherSuiteInfoFn LookupCipherSuiteInfo;
    SCHAN_OPEN_KSP OpenStorageProvider;
    SCHAN_IMPORT_KSP ImportPublicKey;
    SCHAN_FREE_KSP FreeKspObject;
} SCHAN_SSL_API;

static const PCSTR SchanSslNames[] =
{
    "SslOpenProvider",
    "SslFreeObject",
    "SslCreateEphemeralKey",
    "SslExportKey",
    "SslImportKey",
    "SslGenerateMasterKey",
    "SslGeneratePreMasterKey",
    "SslImportMasterKey",
    "SslGenerateSessionKeys",
    "SslEncryptPacket",
    "SslDecryptPacket",
    "SslComputeFinishedHash",
    "SslCreateHandshakeHash",
    "SslHashHandshake",
    "SslComputeSessionHash",
    "SslOpenPrivateKey",
    "SslSignHash",
    "SslExtractEarlyKey",
    "SslExtractHandshakeKey",
    "SslExtractMasterKey",
    "SslExpandTrafficKeys",
    "SslExpandWriteKey",
    "SslExpandExporterMasterKey",
    "SslExpandResumptionMasterKey",
    "SslExpandNextGenTrafficKey",
    "SslLookupCipherSuiteInfo",
    "NCryptOpenStorageProvider",
    "NCryptImportKey",
    "NCryptFreeObject",
};

C_ASSERT(sizeof(SCHAN_SSL_API) == ARRAYSIZE(SchanSslNames) * sizeof(PVOID));

static SCHAN_SSL_API SchanSsl;
static NCRYPT_PROV_HANDLE SchanSslHandle;
static NCRYPT_PROV_HANDLE SchanKspHandle;
static HMODULE SchanSslModule;
static INIT_ONCE SchanSslOnce = INIT_ONCE_STATIC_INIT;
static INIT_ONCE SchanKspOnce = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
SchanSslBind(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    PVOID *Slots = (PVOID *)&SchanSsl;
    SECURITY_STATUS Status;
    ULONG i;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    SchanSslModule = LoadLibraryW(L"ncrypt.dll");
    if (!SchanSslModule)
        return TRUE;

    for (i = 0; i < ARRAYSIZE(SchanSslNames); i++)
    {
        Slots[i] = (PVOID)GetProcAddress(SchanSslModule, SchanSslNames[i]);
        if (!Slots[i])
        {
            DPRINT1("ncrypt.dll lacks %s\n", SchanSslNames[i]);
            ZeroMemory(&SchanSsl, sizeof(SchanSsl));
            return TRUE;
        }
    }

    Status = SchanSsl.OpenProvider(&SchanSslHandle, MS_SCHANNEL_PROVIDER, 0);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("SslOpenProvider failed 0x%lx\n", Status);
        SchanSslHandle = 0;
    }
    return TRUE;
}

BOOLEAN
SchanSslReady(VOID)
{
    InitOnceExecuteOnce(&SchanSslOnce, SchanSslBind, NULL, NULL);
    return SchanSslHandle != 0;
}

NCRYPT_PROV_HANDLE
SchanSslProvider(VOID)
{
    return SchanSslReady() ? SchanSslHandle : 0;
}

/* Server RSA keys are imported into the software KSP, as the provider encrypts through NCryptEncrypt */
static
BOOL
CALLBACK
SchanKspOpen(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    if (SchanSsl.OpenStorageProvider(&SchanKspHandle, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS)
    {
        DPRINT1("Software key storage provider is unavailable\n");
        SchanKspHandle = 0;
    }
    return TRUE;
}

SECURITY_STATUS
SchanSslSuiteInfo(
    _In_ ULONG Version,
    _In_ ULONG SuiteId,
    _In_ ULONG KeyType,
    _Out_ NCRYPT_SSL_CIPHER_SUITE *Info)
{
    if (!SchanSslReady())
        return SEC_E_INTERNAL_ERROR;
    return SchanSsl.LookupCipherSuiteInfo(SchanSslHandle, Version, SuiteId, KeyType, Info, 0);
}

VOID
SchanSslTerm(VOID)
{
    if (SchanKspHandle)
        SchanSsl.FreeKspObject(SchanKspHandle);
    SchanKspHandle = 0;
    if (SchanSslHandle)
        SchanSsl.FreeObject(SchanSslHandle, 0);
    SchanSslHandle = 0;
    if (SchanSslModule)
        FreeLibrary(SchanSslModule);
    SchanSslModule = NULL;
}

VOID
SchanSslFreeKey(
    _Inout_ NCRYPT_KEY_HANDLE *Key)
{
    if (*Key && SchanSsl.FreeObject)
        SchanSsl.FreeObject(*Key, 0);
    *Key = 0;
}

static
VOID
SchanSslFreeHash(
    _In_ NCRYPT_HASH_HANDLE Hash)
{
    if (Hash)
        SchanSsl.FreeObject(Hash, 0);
}

/* Private key operations for keys.c */
SECURITY_STATUS
SchanSslOpenPrivateKey(
    _In_ PCCERT_CONTEXT Cert,
    _Out_ NCRYPT_KEY_HANDLE *Key)
{
    SECURITY_STATUS Status;

    *Key = 0;
    if (!SchanSslReady())
        return SEC_E_INTERNAL_ERROR;

    Status = SchanSsl.OpenPrivateKey(SchanSslHandle, Key, Cert, 0);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("SslOpenPrivateKey failed 0x%lx\n", Status);
        *Key = 0;
        return SEC_E_NO_CREDENTIALS;
    }
    return SEC_E_OK;
}

SECURITY_STATUS
SchanSslSign(
    _In_ NCRYPT_KEY_HANDLE Key,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ ULONG InputSize,
    _Out_writes_bytes_to_(SigMax, *SigSize) PBYTE Sig,
    _In_ ULONG SigMax,
    _Out_ PULONG SigSize,
    _In_ ULONG Flags)
{
    DWORD Result = 0;
    SECURITY_STATUS Status;

    *SigSize = 0;
    Status = SchanSsl.SignHash(SchanSslHandle, Key, Input, InputSize, Sig, SigMax, &Result, Flags);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("SslSignHash failed 0x%lx\n", Status);
        return SEC_E_INTERNAL_ERROR;
    }
    *SigSize = Result;
    return SEC_E_OK;
}

VOID
SchanHashData(
    _In_ SCHAN_HASH Hash,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size,
    _Out_writes_bytes_(SCHAN_MAX_HASH) PBYTE Result)
{
    SymCryptHash(SchanHashAlgorithm(Hash), Data, Size, Result, SCHAN_MAX_HASH);
}

/* The stored transcript is replayed into a provider hash object */
static
SECURITY_STATUS
SchanTranscriptHandle(
    _In_ PSCHAN_CTX Ctx,
    _Out_ NCRYPT_HASH_HANDLE *Hash)
{
    SECURITY_STATUS Status;

    *Hash = 0;
    Status = SchanSsl.CreateHandshakeHash(SchanSslHandle, Hash, Ctx->Version, Ctx->Suite->Id, 0);
    if (Status != ERROR_SUCCESS)
    {
        *Hash = 0;
        return SEC_E_INTERNAL_ERROR;
    }

    if (Ctx->Transcript.Length)
    {
        Status = SchanSsl.HashHandshake(SchanSslHandle, *Hash, Ctx->Transcript.Data,
                                        (DWORD)Ctx->Transcript.Length, 0);
        if (Status != ERROR_SUCCESS)
        {
            SchanSslFreeHash(*Hash);
            *Hash = 0;
            return SEC_E_INTERNAL_ERROR;
        }
    }
    return SEC_E_OK;
}

static
DWORD
SchanSideFlag(
    _In_ PSCHAN_CTX Ctx)
{
    return Ctx->Server ? NCRYPT_SSL_SERVER_FLAG : NCRYPT_SSL_CLIENT_FLAG;
}

/* Ephemeral (EC)DHE keys */

SECURITY_STATUS
SchanEphemeralCreate(
    _Out_ PSCHAN_EPHEMERAL Ephemeral,
    _In_ USHORT Group,
    _In_ USHORT Version,
    _In_ USHORT SuiteId)
{
    SECURITY_STATUS Status;

    Ephemeral->Group = Group;
    Ephemeral->Key = 0;
    if (!SchanSslReady())
        return SEC_E_INTERNAL_ERROR;

    Status = SchanSsl.CreateEphemeralKey(SchanSslHandle, &Ephemeral->Key, Version, SuiteId, Group, 0, NULL, 0, 0);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("SslCreateEphemeralKey(%u) failed 0x%lx\n", Group, Status);
        Ephemeral->Key = 0;
        return SEC_E_INTERNAL_ERROR;
    }
    return SEC_E_OK;
}

static
ULONG
SchanEphemeralBlob(
    _In_ PSCHAN_EPHEMERAL Ephemeral,
    _Out_writes_bytes_(Size) PBYTE Blob,
    _In_ ULONG Size)
{
    DWORD Result = 0;

    if (!Ephemeral->Key)
        return 0;
    if (SchanSsl.ExportKey(SchanSslHandle, Ephemeral->Key, BCRYPT_ECCPUBLIC_BLOB, Blob, Size, &Result, 0) != ERROR_SUCCESS)
        return 0;
    if (Result < sizeof(BCRYPT_ECCKEY_BLOB))
        return 0;
    if (((BCRYPT_ECCKEY_BLOB *)Blob)->cbKey > 66)
        return 0;
    return Result;
}

ULONG
SchanEphemeralPublic(
    _In_ PSCHAN_EPHEMERAL Ephemeral,
    _Out_writes_bytes_(Size) PBYTE Buffer,
    _In_ ULONG Size)
{
    BYTE Blob[SCHAN_ECC_BLOB_MAX];
    BCRYPT_ECCKEY_BLOB *Header = (BCRYPT_ECCKEY_BLOB *)Blob;
    ULONG Field;

    if (!SchanEphemeralBlob(Ephemeral, Blob, sizeof(Blob)))
        return 0;
    Field = Header->cbKey;

    /* X25519 is the bare u coordinate, NIST curves are uncompressed points */
    if (Ephemeral->Group == TLS_GROUP_X25519)
    {
        if (Size < Field)
            return 0;
        CopyMemory(Buffer, Header + 1, Field);
        return Field;
    }

    if (Size < 1 + 2 * Field)
        return 0;
    Buffer[0] = 0x04;
    CopyMemory(Buffer + 1, Header + 1, 2 * Field);
    return 1 + 2 * Field;
}

SECURITY_STATUS
SchanEphemeralImportPeer(
    _In_ PSCHAN_EPHEMERAL Ephemeral,
    _In_reads_bytes_(PeerSize) PCBYTE PeerPoint,
    _In_ ULONG PeerSize,
    _Out_ NCRYPT_KEY_HANDLE *Peer)
{
    BYTE Blob[SCHAN_ECC_BLOB_MAX];
    BCRYPT_ECCKEY_BLOB *Header = (BCRYPT_ECCKEY_BLOB *)Blob;
    PBYTE Point = (PBYTE)(Header + 1);
    ULONG Field;

    *Peer = 0;

    /* The peer blob reuses the header of our own key, which names the curve */
    if (!SchanEphemeralBlob(Ephemeral, Blob, sizeof(Blob)))
        return SEC_E_INTERNAL_ERROR;
    Field = Header->cbKey;

    if (Ephemeral->Group == TLS_GROUP_X25519)
    {
        if (PeerSize != Field)
            return SEC_E_ILLEGAL_MESSAGE;
        CopyMemory(Point, PeerPoint, Field);
        ZeroMemory(Point + Field, Field);
    }
    else
    {
        if (PeerSize != 1 + 2 * Field || PeerPoint[0] != 0x04)
            return SEC_E_ILLEGAL_MESSAGE;
        CopyMemory(Point, PeerPoint + 1, 2 * Field);
    }

    if (SchanSsl.ImportKey(SchanSslHandle, Peer, BCRYPT_ECCPUBLIC_BLOB, Blob,
                           sizeof(*Header) + 2 * Field, 0) != ERROR_SUCCESS)
    {
        *Peer = 0;
        return SEC_E_ILLEGAL_MESSAGE;
    }
    return SEC_E_OK;
}

VOID
SchanEphemeralFree(
    _Inout_ PSCHAN_EPHEMERAL Ephemeral)
{
    SchanSslFreeKey(&Ephemeral->Key);
    Ephemeral->Group = 0;
}

/* RSA public key of the server certificate, loaded into the software KSP */
static
SECURITY_STATUS
SchanImportPeerRsa(
    _In_ PSCHAN_CTX Ctx,
    _Out_ NCRYPT_KEY_HANDLE *Key)
{
    PCERT_PUBLIC_KEY_INFO Info;
    PBYTE Capi = NULL;
    DWORD CapiSize = 0;
    RSAPUBKEY *Rsa;
    SECURITY_STATUS Status;

    *Key = 0;
    if (!Ctx->PeerCert)
        return SEC_E_CERT_UNKNOWN;

    InitOnceExecuteOnce(&SchanKspOnce, SchanKspOpen, NULL, NULL);
    if (!SchanKspHandle)
        return SEC_E_INTERNAL_ERROR;

    Info = &Ctx->PeerCert->pCertInfo->SubjectPublicKeyInfo;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, RSA_CSP_PUBLICKEYBLOB, Info->PublicKey.pbData,
                             Info->PublicKey.cbData, CRYPT_DECODE_ALLOC_FLAG, NULL, &Capi, &CapiSize))
    {
        return SEC_E_ALGORITHM_MISMATCH;
    }

    Status = SEC_E_ALGORITHM_MISMATCH;
    Rsa = (RSAPUBKEY *)(Capi + sizeof(BLOBHEADER));
    if (CapiSize < sizeof(BLOBHEADER) + sizeof(*Rsa) || Rsa->pubexp == 1 ||
        Rsa->bitlen < SCHAN_RSA_KX_MIN || Rsa->bitlen > SCHAN_RSA_KX_MAX)
    {
        goto Done;
    }

    Status = SchanSsl.ImportPublicKey(SchanKspHandle, 0, LEGACY_RSAPUBLIC_BLOB, NULL, Key, Capi, CapiSize, 0);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("NCryptImportKey failed 0x%lx\n", Status);
        *Key = 0;
        Status = SEC_E_INTERNAL_ERROR;
    }

Done:
    LocalFree(Capi);
    return Status;
}

/* TLS 1.2 key exchange */

SECURITY_STATUS
SchanClientExchange(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    NCryptBuffer Buffer;
    NCryptBufferDesc Params;
    NCRYPT_KEY_HANDLE ServerKey;
    ULONG Version = Ctx->HelloVersion;
    BYTE Encrypted[SCHAN_RSA_KX_MAX / 8];
    BYTE Point[160];
    DWORD Size = 0;
    ULONG PointSize;
    SECURITY_STATUS Status;

    if (Ctx->Suite->Exchange == SchanKxRsa)
    {
        Status = SchanImportPeerRsa(Ctx, &ServerKey);
        if (Status != SEC_E_OK)
            return Status;

        /* The pre-master starts with the version offered in ClientHello */
        Buffer.cbBuffer = sizeof(Version);
        Buffer.BufferType = NCRYPTBUFFER_SSL_HIGHEST_VERSION;
        Buffer.pvBuffer = &Version;
        Params.ulVersion = NCRYPTBUFFER_VERSION;
        Params.cBuffers = 1;
        Params.pBuffers = &Buffer;

        Status = SchanSsl.GeneratePreMasterKey(SchanSslHandle, ServerKey, &Ctx->PreMasterKey,
                                               Ctx->Version, Ctx->Suite->Id, &Params, Encrypted,
                                               sizeof(Encrypted), &Size, NCRYPT_SSL_CLIENT_FLAG);
        SchanSsl.FreeKspObject(ServerKey);
        if (Status != ERROR_SUCCESS)
        {
            DPRINT1("SslGeneratePreMasterKey failed 0x%lx\n", Status);
            Ctx->PreMasterKey = 0;
            return SEC_E_INTERNAL_ERROR;
        }

        if (!SchanBufPut16(Msg, Size) || !SchanBufAppend(Msg, Encrypted, Size))
            return SEC_E_INSUFFICIENT_MEMORY;
        return SEC_E_OK;
    }

    Status = SchanEphemeralCreate(&Ctx->Ephemeral, Ctx->Ephemeral.Group, Ctx->Version, Ctx->Suite->Id);
    if (Status == SEC_E_OK)
        Status = SchanEphemeralImportPeer(&Ctx->Ephemeral, Ctx->PeerPoint, Ctx->PeerPointSize, &Ctx->PeerExchangeKey);
    if (Status != SEC_E_OK)
        return Status;

    PointSize = SchanEphemeralPublic(&Ctx->Ephemeral, Point, sizeof(Point));
    if (!PointSize)
        return SEC_E_INTERNAL_ERROR;
    if (!SchanBufPut8(Msg, PointSize) || !SchanBufAppend(Msg, Point, PointSize))
        return SEC_E_INSUFFICIENT_MEMORY;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanServerExchange(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size)
{
    if (Ctx->Suite->Exchange == SchanKxRsa)
    {
        /* Decrypted when the master key is derived */
        SchanBufFree(&Ctx->Exchange);
        return SchanBufAppend(&Ctx->Exchange, Data, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
    }
    return SchanEphemeralImportPeer(&Ctx->Ephemeral, Data, (ULONG)Size, &Ctx->PeerExchangeKey);
}

SECURITY_STATUS
SchanGenerateMaster(
    _Inout_ PSCHAN_CTX Ctx)
{
    NCryptBuffer Buffers[3];
    NCryptBufferDesc Params;
    NCRYPT_HASH_HANDLE Hash;
    BYTE SessionHash[SCHAN_MAX_SESSION_HASH];
    ULONG Version = Ctx->HelloVersion;
    DWORD Size = 0;
    SECURITY_STATUS Status;

    Params.ulVersion = NCRYPTBUFFER_VERSION;
    Params.cBuffers = 0;
    Params.pBuffers = Buffers;

    if (Ctx->UseEms)
    {
        /* RFC 7627: the master secret covers the transcript through ClientKeyExchange */
        Status = SchanTranscriptHandle(Ctx, &Hash);
        if (Status != SEC_E_OK)
            return Status;
        Status = SchanSsl.ComputeSessionHash(SchanSslHandle, Hash, Ctx->Version, SessionHash,
                                             sizeof(SessionHash), &Size, 0);
        SchanSslFreeHash(Hash);
        if (Status != ERROR_SUCCESS)
            return SEC_E_INTERNAL_ERROR;

        Buffers[0].cbBuffer = Size;
        Buffers[0].BufferType = NCRYPTBUFFER_SSL_SESSION_HASH;
        Buffers[0].pvBuffer = SessionHash;
        Params.cBuffers = 1;
    }
    else
    {
        Buffers[0].cbBuffer = SCHAN_RANDOM_SIZE;
        Buffers[0].BufferType = NCRYPTBUFFER_SSL_CLIENT_RANDOM;
        Buffers[0].pvBuffer = Ctx->ClientRandom;
        Buffers[1].cbBuffer = SCHAN_RANDOM_SIZE;
        Buffers[1].BufferType = NCRYPTBUFFER_SSL_SERVER_RANDOM;
        Buffers[1].pvBuffer = Ctx->ServerRandom;
        Params.cBuffers = 2;
    }

    SchanSslFreeKey(&Ctx->MasterKey);
    if (Ctx->Suite->Exchange == SchanKxRsa && Ctx->Server)
    {
        Buffers[Params.cBuffers].cbBuffer = sizeof(Version);
        Buffers[Params.cBuffers].BufferType = NCRYPTBUFFER_SSL_HIGHEST_VERSION;
        Buffers[Params.cBuffers].pvBuffer = &Version;
        Params.cBuffers++;

        Status = SchanSsl.ImportMasterKey(SchanSslHandle, Ctx->Cred->Key.Handle, &Ctx->MasterKey, Ctx->Version,
                                          Ctx->Suite->Id, &Params, Ctx->Exchange.Data,
                                          (DWORD)Ctx->Exchange.Length, NCRYPT_SSL_SERVER_FLAG);
        SchanBufFree(&Ctx->Exchange);
    }
    else if (Ctx->Suite->Exchange == SchanKxRsa)
    {
        Status = SchanSsl.GenerateMasterKey(SchanSslHandle, Ctx->PreMasterKey, 0, &Ctx->MasterKey, Ctx->Version,
                                            Ctx->Suite->Id, &Params, NULL, 0, &Size, NCRYPT_SSL_CLIENT_FLAG);
    }
    else
    {
        Status = SchanSsl.GenerateMasterKey(SchanSslHandle, Ctx->Ephemeral.Key, Ctx->PeerExchangeKey,
                                            &Ctx->MasterKey, Ctx->Version, Ctx->Suite->Id, &Params, NULL, 0,
                                            &Size, SchanSideFlag(Ctx));
    }

    SecureZeroMemory(SessionHash, sizeof(SessionHash));
    SchanSslFreeKey(&Ctx->PreMasterKey);
    SchanSslFreeKey(&Ctx->PeerExchangeKey);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("Master key derivation failed 0x%lx\n", Status);
        Ctx->MasterKey = 0;
        return SEC_E_INTERNAL_ERROR;
    }
    return SEC_E_OK;
}

VOID
SchanDirectionClear(
    _Inout_ PSCHAN_DIRECTION Dir)
{
    SchanSslFreeKey(&Dir->Key);
    SchanSslFreeKey(&Dir->Traffic);
    ZeroMemory(Dir, sizeof(*Dir));
}

SECURITY_STATUS
SchanGenerateSessionKeys(
    _Inout_ PSCHAN_CTX Ctx)
{
    NCryptBuffer Buffers[2];
    NCryptBufferDesc Params;
    NCRYPT_KEY_HANDLE Read = 0, Write = 0;
    SIZE_T MacSize = 0;
    SECURITY_STATUS Status;

    Buffers[0].cbBuffer = SCHAN_RANDOM_SIZE;
    Buffers[0].BufferType = NCRYPTBUFFER_SSL_CLIENT_RANDOM;
    Buffers[0].pvBuffer = Ctx->ClientRandom;
    Buffers[1].cbBuffer = SCHAN_RANDOM_SIZE;
    Buffers[1].BufferType = NCRYPTBUFFER_SSL_SERVER_RANDOM;
    Buffers[1].pvBuffer = Ctx->ServerRandom;
    Params.ulVersion = NCRYPTBUFFER_VERSION;
    Params.cBuffers = ARRAYSIZE(Buffers);
    Params.pBuffers = Buffers;

    Status = SchanSsl.GenerateSessionKeys(SchanSslHandle, Ctx->MasterKey, &Read, &Write, &Params, SchanSideFlag(Ctx));
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("SslGenerateSessionKeys failed 0x%lx\n", Status);
        return SEC_E_INTERNAL_ERROR;
    }

    if (Ctx->Suite->Bulk != SchanBulkAesGcm)
        MacSize = SchanHashSize((SCHAN_HASH)Ctx->Suite->MacHash);

    SchanDirectionClear(&Ctx->PendingRead);
    SchanDirectionClear(&Ctx->PendingWrite);
    Ctx->PendingRead.Key = Read;
    Ctx->PendingRead.Suite = Ctx->Suite;
    Ctx->PendingRead.MacSize = MacSize;
    Ctx->PendingWrite.Key = Write;
    Ctx->PendingWrite.Suite = Ctx->Suite;
    Ctx->PendingWrite.MacSize = MacSize;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanComputeFinished(
    _In_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN FromClient,
    _Out_writes_bytes_(SCHAN_VERIFY_SIZE) PBYTE Verify)
{
    NCRYPT_HASH_HANDLE Hash;
    SECURITY_STATUS Status;

    Status = SchanTranscriptHandle(Ctx, &Hash);
    if (Status != SEC_E_OK)
        return Status;

    Status = SchanSsl.ComputeFinishedHash(SchanSslHandle, Ctx->MasterKey, Hash, Verify, SCHAN_VERIFY_SIZE,
                                          FromClient ? NCRYPT_SSL_CLIENT_FLAG : NCRYPT_SSL_SERVER_FLAG);
    SchanSslFreeHash(Hash);
    return Status == ERROR_SUCCESS ? SEC_E_OK : SEC_E_INTERNAL_ERROR;
}

VOID
SchanKeyScheduleFree(
    _Inout_ PSCHAN_CTX Ctx)
{
    /* A cached session owns the master key */
    if (Ctx->MasterShared)
        Ctx->MasterKey = 0;
    Ctx->MasterShared = FALSE;
    SchanCacheRelease(Ctx->Session);
    Ctx->Session = NULL;
    SchanSslFreeKey(&Ctx->MasterKey);
    SchanSslFreeKey(&Ctx->PreMasterKey);
    SchanSslFreeKey(&Ctx->PeerExchangeKey);
    SchanSslFreeKey(&Ctx->Secret);
    SchanSslFreeKey(&Ctx->ClientHsTraffic);
    SchanSslFreeKey(&Ctx->ServerHsTraffic);
    SchanSslFreeKey(&Ctx->ClientApTraffic);
    SchanSslFreeKey(&Ctx->ExporterSecret);
    SchanSslFreeKey(&Ctx->ResumptionSecret);
    SchanBufFree(&Ctx->Exchange);
}

/* Record sizes */

SIZE_T
SchanRecordHeaderSize(
    _In_ PCSCHAN_SUITE Suite)
{
    if (!Suite || SchanSuiteIsTls13(Suite))
        return SCHAN_RECORD_HEADER;
    if (Suite->Bulk == SchanBulkAesGcm)
        return SCHAN_RECORD_HEADER + SCHAN_GCM_EXPLICIT;
    return SCHAN_RECORD_HEADER + SCHAN_AES_BLOCK;
}

SIZE_T
SchanRecordTrailerSize(
    _In_ PCSCHAN_SUITE Suite)
{
    if (!Suite)
        return 0;
    if (SchanSuiteIsTls13(Suite))
        return 1 + SCHAN_TLS13_TAG;
    if (Suite->Bulk == SchanBulkAesGcm)
        return SCHAN_GCM_TAG;
    return SchanHashSize((SCHAN_HASH)Suite->MacHash) + SCHAN_AES_BLOCK;
}

SIZE_T
SchanRecordOverhead(
    _In_ PSCHAN_DIRECTION Dir,
    _In_ SIZE_T PlainSize)
{
    SIZE_T Body;

    if (!Dir->Active)
        return SCHAN_RECORD_HEADER;
    if (Dir->Tls13)
        return SCHAN_RECORD_HEADER + 1 + SCHAN_TLS13_TAG;
    if (Dir->Suite->Bulk == SchanBulkAesGcm)
        return SCHAN_RECORD_HEADER + SCHAN_GCM_EXPLICIT + SCHAN_GCM_TAG;

    Body = PlainSize + Dir->MacSize + 1;
    Body = (Body + SCHAN_AES_BLOCK - 1) & ~(SIZE_T)(SCHAN_AES_BLOCK - 1);
    return SCHAN_RECORD_HEADER + SCHAN_AES_BLOCK + Body - PlainSize;
}

/* Record protection */

SECURITY_STATUS
SchanSealRecord(
    _Inout_ PSCHAN_DIRECTION Dir,
    _In_ UCHAR Type,
    _In_ USHORT Version,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size,
    _Inout_ PSCHAN_BUF Out)
{
    SIZE_T Room = SchanRecordOverhead(Dir, Size) + Size;
    SIZE_T Lead;
    PBYTE Record;
    DWORD Result = 0;
    SECURITY_STATUS Status;

    if (Size > SCHAN_MAX_PLAINTEXT)
        return SEC_E_ENCRYPT_FAILURE;
    if (!SchanBufReserve(Out, Room))
        return SEC_E_INSUFFICIENT_MEMORY;
    Record = Out->Data + Out->Length;

    if (!Dir->Active)
    {
        Record[0] = Type;
        Record[1] = (BYTE)(Version >> 8);
        Record[2] = (BYTE)Version;
        Record[3] = (BYTE)(Size >> 8);
        Record[4] = (BYTE)Size;
        CopyMemory(Record + SCHAN_RECORD_HEADER, Data, Size);
        Out->Length += SCHAN_RECORD_HEADER + Size;
        return SEC_E_OK;
    }

    if (Dir->Tls13)
    {
        /* TLSInnerPlaintext is the content then the real type, sealed in place */
        MoveMemory(Record + SCHAN_RECORD_HEADER, Data, Size);
        Record[SCHAN_RECORD_HEADER + Size] = Type;
        Status = SchanSsl.EncryptPacket(SchanSslHandle, Dir->Key, Record + SCHAN_RECORD_HEADER, (DWORD)Size + 1,
                                        Record, (DWORD)Room, &Result, Dir->Sequence, TLS_CONTENT_APPDATA, 0);
    }
    else
    {
        Lead = SchanRecordHeaderSize(Dir->Suite);
        MoveMemory(Record + Lead, Data, Size);
        Status = SchanSsl.EncryptPacket(SchanSslHandle, Dir->Key, Record + Lead, (DWORD)Size,
                                        Record, (DWORD)Room, &Result, Dir->Sequence, Type, 0);
    }
    if (Status != ERROR_SUCCESS || Result > Room)
    {
        DPRINT1("SslEncryptPacket failed 0x%lx\n", Status);
        return SEC_E_ENCRYPT_FAILURE;
    }

    Dir->Sequence++;
    Out->Length += Result;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanOpenRecord(
    _Inout_ PSCHAN_DIRECTION Dir,
    _Inout_updates_bytes_(RecordSize) PBYTE Record,
    _In_ SIZE_T RecordSize,
    _Out_ PUCHAR Type,
    _Out_ PBYTE *Plain,
    _Out_ PSIZE_T PlainSize,
    _Out_ PUCHAR Alert)
{
    SIZE_T Body = RecordSize - SCHAN_RECORD_HEADER;
    SIZE_T Lead;
    DWORD Length = 0;
    PBYTE Payload;
    SECURITY_STATUS Status;

    *Type = Record[0];
    *Plain = Record + SCHAN_RECORD_HEADER;
    *PlainSize = 0;
    *Alert = 0;

    if (!Dir->Active)
    {
        if (Body > SCHAN_MAX_PLAINTEXT)
        {
            *Alert = TLS1_ALERT_RECORD_OVERFLOW;
            return SEC_E_ILLEGAL_MESSAGE;
        }
        *PlainSize = Body;
        return SEC_E_OK;
    }

    if (Dir->Tls13)
    {
        if (Record[0] != TLS_CONTENT_APPDATA)
        {
            *Alert = TLS1_ALERT_UNEXPECTED_MESSAGE;
            return SEC_E_ILLEGAL_MESSAGE;
        }
        if (Body > SCHAN_MAX_PLAINTEXT + 256)
        {
            *Alert = TLS1_ALERT_RECORD_OVERFLOW;
            return SEC_E_ILLEGAL_MESSAGE;
        }
        if (Body < SCHAN_TLS13_TAG + 1)
        {
            *Alert = TLS1_ALERT_BAD_RECORD_MAC;
            return SEC_E_DECRYPT_FAILURE;
        }

        Payload = Record + SCHAN_RECORD_HEADER;
        Status = SchanSsl.DecryptPacket(SchanSslHandle, Dir->Key, Record, (DWORD)RecordSize, Payload,
                                        (DWORD)Body, &Length, Dir->Sequence, 0);
        if (Status != ERROR_SUCCESS)
        {
            *Alert = TLS1_ALERT_BAD_RECORD_MAC;
            return SEC_E_DECRYPT_FAILURE;
        }
        Dir->Sequence++;

        /* The real content type is the last nonzero byte */
        while (Length && !Payload[Length - 1])
            Length -= 1;
        if (!Length)
        {
            *Alert = TLS1_ALERT_UNEXPECTED_MESSAGE;
            return SEC_E_ILLEGAL_MESSAGE;
        }
        Length -= 1;
        *Type = Payload[Length];
    }
    else
    {
        Lead = SchanRecordHeaderSize(Dir->Suite);
        if (RecordSize < Lead)
        {
            *Alert = TLS1_ALERT_BAD_RECORD_MAC;
            return SEC_E_DECRYPT_FAILURE;
        }

        Payload = Record + Lead;
        Status = SchanSsl.DecryptPacket(SchanSslHandle, Dir->Key, Record, (DWORD)RecordSize, Payload,
                                        (DWORD)(RecordSize - Lead), &Length, Dir->Sequence, 0);
        if (Status != ERROR_SUCCESS)
        {
            *Alert = TLS1_ALERT_BAD_RECORD_MAC;
            return SEC_E_DECRYPT_FAILURE;
        }
        Dir->Sequence++;
    }

    if (Length > SCHAN_MAX_PLAINTEXT)
    {
        *Alert = TLS1_ALERT_RECORD_OVERFLOW;
        return SEC_E_ILLEGAL_MESSAGE;
    }

    *Plain = Payload;
    *PlainSize = Length;
    return SEC_E_OK;
}

/* TLS 1.3 key schedule */

SECURITY_STATUS
SchanTls13HandshakeSecrets(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_EPHEMERAL Own,
    _In_ NCRYPT_KEY_HANDLE Peer)
{
    NCRYPT_KEY_HANDLE Early = 0, Handshake = 0;
    NCRYPT_HASH_HANDLE Hash = 0;
    SECURITY_STATUS Status;

    SchanSslFreeKey(&Ctx->ClientHsTraffic);
    SchanSslFreeKey(&Ctx->ServerHsTraffic);
    SchanSslFreeKey(&Ctx->Secret);

    Status = SchanSsl.ExtractEarlyKey(SchanSslHandle, 0, &Early, Ctx->Version, Ctx->Suite->Id, NULL, 0);
    if (Status == ERROR_SUCCESS)
        Status = SchanSsl.ExtractHandshakeKey(SchanSslHandle, Own->Key, Peer, Early, &Handshake, NULL, 0);
    if (Status == ERROR_SUCCESS && SchanTranscriptHandle(Ctx, &Hash) != SEC_E_OK)
        Status = NTE_FAIL;
    if (Status == ERROR_SUCCESS)
    {
        Status = SchanSsl.ExpandTrafficKeys(SchanSslHandle, Handshake, Hash, &Ctx->ClientHsTraffic,
                                            &Ctx->ServerHsTraffic, NULL, 0);
    }
    if (Status == ERROR_SUCCESS)
        Status = SchanSsl.ExtractMasterKey(SchanSslHandle, Handshake, &Ctx->Secret, NULL, 0);

    SchanSslFreeHash(Hash);
    SchanSslFreeKey(&Handshake);
    SchanSslFreeKey(&Early);
    if (Status != ERROR_SUCCESS)
    {
        DPRINT1("TLS 1.3 handshake secrets failed 0x%lx\n", Status);
        return SEC_E_INTERNAL_ERROR;
    }
    return SEC_E_OK;
}

/* Application and exporter secrets cover the transcript through the server Finished */
SECURITY_STATUS
SchanTls13AppSecrets(
    _Inout_ PSCHAN_CTX Ctx,
    _Out_ NCRYPT_KEY_HANDLE *ClientTraffic,
    _Out_ NCRYPT_KEY_HANDLE *ServerTraffic)
{
    NCRYPT_HASH_HANDLE Hash;
    SECURITY_STATUS Status;

    *ClientTraffic = 0;
    *ServerTraffic = 0;
    if (SchanTranscriptHandle(Ctx, &Hash) != SEC_E_OK)
        return SEC_E_INTERNAL_ERROR;

    SchanSslFreeKey(&Ctx->ExporterSecret);
    Status = SchanSsl.ExpandTrafficKeys(SchanSslHandle, Ctx->Secret, Hash, ClientTraffic, ServerTraffic, NULL, 0);
    if (Status == ERROR_SUCCESS)
        Status = SchanSsl.ExpandExporterMasterKey(SchanSslHandle, Ctx->Secret, Hash, &Ctx->ExporterSecret, NULL, 0);
    SchanSslFreeHash(Hash);

    if (Status != ERROR_SUCCESS)
    {
        SchanSslFreeKey(ClientTraffic);
        SchanSslFreeKey(ServerTraffic);
        return SEC_E_INTERNAL_ERROR;
    }
    return SEC_E_OK;
}

SECURITY_STATUS
SchanTls13ResumptionSecret(
    _Inout_ PSCHAN_CTX Ctx)
{
    NCRYPT_HASH_HANDLE Hash;
    SECURITY_STATUS Status;

    if (SchanTranscriptHandle(Ctx, &Hash) != SEC_E_OK)
        return SEC_E_INTERNAL_ERROR;

    SchanSslFreeKey(&Ctx->ResumptionSecret);
    Status = SchanSsl.ExpandResumptionMasterKey(SchanSslHandle, Ctx->Secret, Hash, &Ctx->ResumptionSecret, NULL, 0);
    SchanSslFreeHash(Hash);
    return Status == ERROR_SUCCESS ? SEC_E_OK : SEC_E_INTERNAL_ERROR;
}

SECURITY_STATUS
SchanTls13Finished(
    _In_ PSCHAN_CTX Ctx,
    _In_ NCRYPT_KEY_HANDLE Traffic,
    _Out_writes_bytes_(SCHAN_MAX_HASH) PBYTE Verify)
{
    NCRYPT_HASH_HANDLE Hash;
    SECURITY_STATUS Status;

    if (SchanTranscriptHandle(Ctx, &Hash) != SEC_E_OK)
        return SEC_E_INTERNAL_ERROR;

    Status = SchanSsl.ComputeFinishedHash(SchanSslHandle, Traffic, Hash, Verify,
                                          SchanHashSize((SCHAN_HASH)Ctx->Suite->PrfHash), 0);
    SchanSslFreeHash(Hash);
    return Status == ERROR_SUCCESS ? SEC_E_OK : SEC_E_INTERNAL_ERROR;
}

/* Record key for one direction; with Take the direction keeps the traffic secret for KeyUpdate */
SECURITY_STATUS
SchanTrafficKeys(
    _Inout_ PSCHAN_DIRECTION Dir,
    _In_ PCSCHAN_SUITE Suite,
    _Inout_ NCRYPT_KEY_HANDLE *Traffic,
    _In_ BOOLEAN Take)
{
    NCRYPT_KEY_HANDLE Write = 0;

    if (SchanSsl.ExpandWriteKey(SchanSslHandle, *Traffic, &Write, NULL, 0) != ERROR_SUCCESS)
        return SEC_E_INTERNAL_ERROR;

    SchanDirectionClear(Dir);
    Dir->Key = Write;
    if (Take)
    {
        Dir->Traffic = *Traffic;
        *Traffic = 0;
    }
    Dir->Suite = Suite;
    Dir->Tls13 = TRUE;
    Dir->Active = TRUE;
    return SEC_E_OK;
}

/* Moves one direction to the next traffic secret after a KeyUpdate */
SECURITY_STATUS
SchanTrafficUpdate(
    _Inout_ PSCHAN_DIRECTION Dir)
{
    NCRYPT_KEY_HANDLE Next = 0;
    SECURITY_STATUS Status;

    if (!Dir->Traffic)
        return SEC_E_INTERNAL_ERROR;
    if (SchanSsl.ExpandNextGenTrafficKey(SchanSslHandle, Dir->Traffic, &Next, NULL, 0) != ERROR_SUCCESS)
        return SEC_E_INTERNAL_ERROR;

    Status = SchanTrafficKeys(Dir, Dir->Suite, &Next, TRUE);
    SchanSslFreeKey(&Next);
    return Status;
}
