/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TLS 1.0 to 1.2 master secrets, key blocks and finished values
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

#define NSP_FLAG_SIDE_MASK  (NCRYPT_SSL_CLIENT_FLAG | NCRYPT_SSL_SERVER_FLAG)
#define NSP_MAX_PARAMS      64
#define NSP_MAX_CLEAR_KEY   256

typedef struct _NSP_PARAMS
{
    PCBYTE ClientRandom;
    PCBYTE ServerRandom;
    PCBYTE SessionHash;
    ULONG SessionHashSize;
    ULONG HighestVersion;
} NSP_PARAMS, *PNSP_PARAMS;

static const CHAR NspMasterLabel[] = "master secret";
static const CHAR NspExtendedLabel[] = "extended master secret";
static const CHAR NspExpansionLabel[] = "key expansion";

VOID
NspPrf(
    _In_ ULONG Protocol,
    _In_ NSP_HASH_ID Hash,
    _In_reads_bytes_(SecretSize) PCBYTE Secret,
    _In_ SIZE_T SecretSize,
    _In_reads_bytes_(LabelSize) PCBYTE Label,
    _In_ SIZE_T LabelSize,
    _In_reads_bytes_(SeedSize) PCBYTE Seed,
    _In_ SIZE_T SeedSize,
    _Out_writes_bytes_(OutSize) PBYTE Out,
    _In_ SIZE_T OutSize)
{
    if (Protocol < NSP_TLS1_2 || Protocol == 0xFEFF || Hash == NspHashMd5Sha1)
    {
        SymCryptTlsPrf1_1(Secret, SecretSize, Label, LabelSize, Seed, SeedSize, Out, OutSize);
        return;
    }
    SymCryptTlsPrf1_2(NspMacAlgorithm(Hash), Secret, SecretSize, Label, LabelSize, Seed, SeedSize, Out, OutSize);
}

static
SECURITY_STATUS
NspParseParams(
    _In_opt_ PNCryptBufferDesc List,
    _In_ ULONG Protocol,
    _Out_ PNSP_PARAMS Params)
{
    ULONG i;
    PNCryptBuffer Buffer;

    ZeroMemory(Params, sizeof(*Params));
    if (!List)
        return ERROR_SUCCESS;
    if (List->ulVersion != NCRYPTBUFFER_VERSION || List->cBuffers > NSP_MAX_PARAMS || !List->pBuffers)
        return NTE_INVALID_PARAMETER;

    for (i = 0; i < List->cBuffers; i++)
    {
        Buffer = &List->pBuffers[i];
        if (!Buffer->pvBuffer || !Buffer->cbBuffer)
            return NTE_INVALID_PARAMETER;

        switch (Buffer->BufferType)
        {
            case NCRYPTBUFFER_SSL_CLIENT_RANDOM:
                if (Buffer->cbBuffer != NSP_RANDOM_SIZE || Params->SessionHash)
                    return NTE_INVALID_PARAMETER;
                Params->ClientRandom = Buffer->pvBuffer;
                break;

            case NCRYPTBUFFER_SSL_SERVER_RANDOM:
                if (Buffer->cbBuffer != NSP_RANDOM_SIZE || Params->SessionHash)
                    return NTE_INVALID_PARAMETER;
                Params->ServerRandom = Buffer->pvBuffer;
                break;

            case NCRYPTBUFFER_SSL_HIGHEST_VERSION:
                if (Buffer->cbBuffer == sizeof(ULONG))
                    Params->HighestVersion = *(PULONG)Buffer->pvBuffer;
                break;

            case NCRYPTBUFFER_SSL_CLEAR_KEY:
                if (Buffer->cbBuffer > NSP_MAX_CLEAR_KEY)
                    return NTE_INVALID_PARAMETER;
                break;

            case NCRYPTBUFFER_SSL_SESSION_HASH:
                if (Params->ClientRandom || Params->ServerRandom || Protocol < NSP_TLS1_0)
                    return NTE_INVALID_PARAMETER;
                if (Buffer->cbBuffer != 32 && Buffer->cbBuffer != 36 &&
                    Buffer->cbBuffer != 48 && Buffer->cbBuffer != 64)
                {
                    return NTE_INVALID_PARAMETER;
                }
                Params->SessionHash = Buffer->pvBuffer;
                Params->SessionHashSize = Buffer->cbBuffer;
                break;

            default:
                break;
        }
    }

    if (!Params->ClientRandom != !Params->ServerRandom)
        return NTE_INVALID_PARAMETER;
    return ERROR_SUCCESS;
}

/* Turns a pre-master secret into a 48 byte master key object */
static
SECURITY_STATUS
NspFinishMaster(
    _In_ ULONG Protocol,
    _In_ PCNSP_SUITE Suite,
    _In_ PNSP_PARAMS Params,
    _In_reads_bytes_(PreSize) PCBYTE PreMaster,
    _In_ ULONG PreSize,
    _Out_ NCRYPT_KEY_HANDLE *Result)
{
    NSP_HASH_ID Prf = NspSuitePrf(Suite, Protocol);
    BYTE Seed[2 * NSP_RANDOM_SIZE];
    PNSP_KEY Key;

    if (!Params->SessionHash && !Params->ClientRandom)
        return NTE_INVALID_PARAMETER;

    Key = NspNewKey(NspKeyMaster, Protocol, Suite);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->SecretSize = NSP_MASTER_SIZE;

    if (Params->SessionHash)
    {
        NspPrf(Protocol, Prf, PreMaster, PreSize, (PCBYTE)NspExtendedLabel, sizeof(NspExtendedLabel) - 1,
               Params->SessionHash, Params->SessionHashSize, Key->Secret, NSP_MASTER_SIZE);
    }
    else
    {
        CopyMemory(Seed, Params->ClientRandom, NSP_RANDOM_SIZE);
        CopyMemory(Seed + NSP_RANDOM_SIZE, Params->ServerRandom, NSP_RANDOM_SIZE);
        NspPrf(Protocol, Prf, PreMaster, PreSize, (PCBYTE)NspMasterLabel, sizeof(NspMasterLabel) - 1,
               Seed, sizeof(Seed), Key->Secret, NSP_MASTER_SIZE);
    }

    *Result = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

/* RSA key exchange: fresh pre-master secret, encrypted with the server's CNG public key */
static
SECURITY_STATUS
NspEncryptPreMaster(
    _In_ NCRYPT_KEY_HANDLE Public,
    _In_ ULONG Version,
    _Out_writes_bytes_(NSP_MASTER_SIZE) PBYTE PreMaster,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult)
{
    SECURITY_STATUS Status;

    PreMaster[0] = (BYTE)(Version >> 8);
    PreMaster[1] = (BYTE)Version;
    if (!NspRandom(PreMaster + 2, NSP_MASTER_SIZE - 2))
        return NTE_FAIL;

    Status = NCryptEncrypt(Public, PreMaster, NSP_MASTER_SIZE, NULL, pbOutput, cbOutput, pcbResult,
                           NCRYPT_PAD_PKCS1_FLAG);
    if (Status != ERROR_SUCCESS)
        SecureZeroMemory(PreMaster, NSP_MASTER_SIZE);
    return Status;
}

SECURITY_STATUS
WINAPI
NspGenerateMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;
    PNSP_KEY Private = hPrivateKey ? NspKey(hPrivateKey) : NULL;
    PNSP_KEY Public;
    NSP_PARAMS Params;
    BYTE Secret[132];
    ULONG SecretSize = 0;
    SECURITY_STATUS Status;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phMasterKey || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if ((dwFlags & ~NSP_FLAG_SIDE_MASK) || !(dwFlags & NSP_FLAG_SIDE_MASK))
        return NTE_BAD_FLAGS;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite || dwProtocol == NSP_TLS1_3)
        return NTE_NOT_SUPPORTED;
    if (!pParameterList)
        return NTE_INVALID_PARAMETER;

    Status = NspParseParams(pParameterList, dwProtocol, &Params);
    if (Status != ERROR_SUCCESS)
        return Status;

    *pcbResult = 0;
    switch (Suite->Kx)
    {
        case NspKxEcdh:
            Public = hPublicKey ? NspKey(hPublicKey) : NULL;
            if (!Private || !Public)
                return NTE_INVALID_HANDLE;
            Status = NspAgree(Private, Public, Secret, &SecretSize);
            break;

        case NspKxRsa:
            if (Private && Private->Kind == NspKeyPreMaster)
            {
                CopyMemory(Secret, Private->Secret, NSP_MASTER_SIZE);
                SecretSize = NSP_MASTER_SIZE;
                Status = ERROR_SUCCESS;
                break;
            }
            if (!hPublicKey)
                return NTE_INVALID_HANDLE;
            Status = NspEncryptPreMaster(hPublicKey, Params.HighestVersion ? Params.HighestVersion : dwProtocol,
                                         Secret, pbOutput, cbOutput, pcbResult);
            SecretSize = NSP_MASTER_SIZE;
            break;

        default:
            return NTE_NOT_SUPPORTED;
    }

    if (Status == ERROR_SUCCESS)
        Status = NspFinishMaster(dwProtocol, Suite, &Params, Secret, SecretSize, phMasterKey);

    SecureZeroMemory(Secret, sizeof(Secret));
    return Status;
}

SECURITY_STATUS
WINAPI
NspGeneratePreMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _Out_ NCRYPT_KEY_HANDLE *phPremasterKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;
    PNSP_KEY Key;
    NSP_PARAMS Params;
    SECURITY_STATUS Status;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phPremasterKey || !pcbResult || !pParameterList)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SSL_CLIENT_FLAG)
        return NTE_BAD_FLAGS;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite || Suite->Kx != NspKxRsa)
        return NTE_NOT_SUPPORTED;

    Status = NspParseParams(pParameterList, dwProtocol, &Params);
    if (Status != ERROR_SUCCESS)
        return Status;

    Key = NspNewKey(NspKeyPreMaster, dwProtocol, Suite);
    if (!Key)
        return NTE_NO_MEMORY;

    Status = NspEncryptPreMaster(hPublicKey, Params.HighestVersion ? Params.HighestVersion : dwProtocol,
                                 Key->Secret, pbOutput, cbOutput, pcbResult);
    if (Status != ERROR_SUCCESS)
    {
        NspDeleteKey(Key);
        return Status;
    }

    Key->SecretSize = NSP_MASTER_SIZE;
    *phPremasterKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspImportMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList,
    _In_reads_bytes_(cbEncryptedKey) PBYTE pbEncryptedKey,
    _In_ DWORD cbEncryptedKey,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;
    PNSP_KEY Private = NspKey(hPrivateKey);
    NSP_PARAMS Params;
    BYTE Fallback[NSP_MASTER_SIZE];
    BYTE Decrypted[1024];
    ULONG DecryptedSize = 0;
    ULONG Expected;
    BOOLEAN Good;
    SECURITY_STATUS Status;
    ULONG i;

    if (!NspProvider(hSslProvider) || !Private || Private->Kind != NspKeyPrivate)
        return NTE_INVALID_HANDLE;
    if (!phMasterKey || !pbEncryptedKey)
        return NTE_INVALID_PARAMETER;
    if ((dwFlags & ~NSP_FLAG_SIDE_MASK) || !(dwFlags & NSP_FLAG_SIDE_MASK))
        return NTE_BAD_FLAGS;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite || Suite->Kx != NspKxRsa)
        return NTE_NOT_SUPPORTED;

    Status = NspParseParams(pParameterList, dwProtocol, &Params);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* A bad block must look the same as a good one, so a random secret stands in (RFC 5246 7.4.7.1) */
    if (!NspRandom(Fallback, sizeof(Fallback)))
        return NTE_FAIL;
    Expected = Params.HighestVersion ? Params.HighestVersion : dwProtocol;

    Status = NspPrivateDecrypt(&Private->Private, pbEncryptedKey, cbEncryptedKey, Decrypted, sizeof(Decrypted),
                               &DecryptedSize);
    Good = (Status == ERROR_SUCCESS && DecryptedSize == NSP_MASTER_SIZE &&
            Decrypted[0] == (BYTE)(Expected >> 8) && Decrypted[1] == (BYTE)Expected);
    if (Good)
    {
        for (i = 0; i < NSP_MASTER_SIZE; i++)
            Fallback[i] = Decrypted[i];
    }

    Status = NspFinishMaster(dwProtocol, Suite, &Params, Fallback, NSP_MASTER_SIZE, phMasterKey);
    SecureZeroMemory(Fallback, sizeof(Fallback));
    SecureZeroMemory(Decrypted, sizeof(Decrypted));
    return Status;
}

SECURITY_STATUS
WINAPI
NspGenerateSessionKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _Out_ NCRYPT_KEY_HANDLE *phReadKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey,
    _In_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Master = NspKey(hMasterKey);
    PCNSP_SUITE Suite;
    NSP_PARAMS Params;
    BYTE Seed[2 * NSP_RANDOM_SIZE];
    BYTE Block[2 * (64 + 32 + 16)];
    ULONG MacSize, KeySize, IvSize;
    PCBYTE ClientMac, ServerMac, ClientKey, ServerKey, ClientIv, ServerIv;
    PNSP_KEY Client = NULL, Server = NULL;
    SECURITY_STATUS Status;

    if (!NspProvider(hSslProvider) || !Master || Master->Kind != NspKeyMaster)
        return NTE_INVALID_HANDLE;
    if (!phReadKey || !phWriteKey)
        return NTE_INVALID_PARAMETER;
    if ((dwFlags & ~NSP_FLAG_SIDE_MASK) || !(dwFlags & NSP_FLAG_SIDE_MASK))
        return NTE_BAD_FLAGS;

    Suite = Master->Suite;
    if (Suite->Export)
        return NTE_NOT_SUPPORTED;

    Status = NspParseParams(pParameterList, Master->Protocol, &Params);
    if (Status != ERROR_SUCCESS)
        return Status;
    if (!Params.ClientRandom)
        return NTE_INVALID_PARAMETER;

    MacSize = Suite->HashBytes;
    KeySize = Suite->KeyBytes;
    if (Suite->Bulk == NspBulkAesGcm)
        IvSize = 4;
    else if (Master->Protocol == NSP_TLS1_0 && Suite->BlockSize > 1)
        IvSize = Suite->BlockSize;
    else
        IvSize = 0;

    CopyMemory(Seed, Params.ServerRandom, NSP_RANDOM_SIZE);
    CopyMemory(Seed + NSP_RANDOM_SIZE, Params.ClientRandom, NSP_RANDOM_SIZE);
    NspPrf(Master->Protocol, NspSuitePrf(Suite, Master->Protocol), Master->Secret, Master->SecretSize,
           (PCBYTE)NspExpansionLabel, sizeof(NspExpansionLabel) - 1, Seed, sizeof(Seed),
           Block, 2 * (MacSize + KeySize + IvSize));

    ClientMac = Block;
    ServerMac = ClientMac + MacSize;
    ClientKey = ServerMac + MacSize;
    ServerKey = ClientKey + KeySize;
    ClientIv = ServerKey + KeySize;
    ServerIv = ClientIv + IvSize;

    Client = NspNewKey(NspKeyRecord, Master->Protocol, Suite);
    Server = NspNewKey(NspKeyRecord, Master->Protocol, Suite);
    if (!Client || !Server)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }

    Status = NspRecordSetup(Client, ClientMac, MacSize, ClientKey, ClientIv, IvSize);
    if (Status == ERROR_SUCCESS)
        Status = NspRecordSetup(Server, ServerMac, MacSize, ServerKey, ServerIv, IvSize);
    if (Status != ERROR_SUCCESS)
        goto Done;

    if (dwFlags & NCRYPT_SSL_SERVER_FLAG)
    {
        *phReadKey = (NCRYPT_KEY_HANDLE)Client;
        *phWriteKey = (NCRYPT_KEY_HANDLE)Server;
    }
    else
    {
        *phReadKey = (NCRYPT_KEY_HANDLE)Server;
        *phWriteKey = (NCRYPT_KEY_HANDLE)Client;
    }
    Client = NULL;
    Server = NULL;

Done:
    if (Client)
        NspDeleteKey(Client);
    if (Server)
        NspDeleteKey(Server);
    SecureZeroMemory(Block, sizeof(Block));
    return Status;
}

SECURITY_STATUS
WINAPI
NspComputeFinishedHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Master = NspKey(hMasterKey);
    PNSP_HASH Hash = NspHashObject(hHandshakeHash);
    BYTE Value[NSP_MAX_HASH * 2];
    ULONG Size;
    PCSTR Label;

    if (!NspProvider(hSslProvider) || !Hash || !Master)
        return NTE_INVALID_HANDLE;
    if (!pbOutput || !cbOutput)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NSP_FLAG_SIDE_MASK)
        return NTE_BAD_FLAGS;

    if (Master->Kind == NspKeySecret && Master->Protocol == NSP_TLS1_3)
        return NspFinished13(Master, Hash, pbOutput, cbOutput);
    if (Master->Kind != NspKeyMaster)
        return NTE_INVALID_HANDLE;

    Label = (dwFlags & NCRYPT_SSL_SERVER_FLAG) ? "server finished" : "client finished";
    NspHashValue(Hash, Value, &Size);
    NspPrf(Master->Protocol, NspSuitePrf(Master->Suite, Master->Protocol), Master->Secret, Master->SecretSize,
           (PCBYTE)Label, strlen(Label), Value, Size, pbOutput, cbOutput);
    SecureZeroMemory(Value, sizeof(Value));
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExportKeyingMaterial(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ PSTR sLabel,
    _In_reads_bytes_opt_(cbRandoms) PBYTE pbRandoms,
    _In_ DWORD cbRandoms,
    _In_reads_bytes_opt_(cbContextValue) PBYTE pbContextValue,
    _In_ WORD cbContextValue,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Master = NspKey(hMasterKey);
    PBYTE Seed;
    SIZE_T SeedSize;

    if (!NspProvider(hSslProvider) || !Master)
        return NTE_INVALID_HANDLE;
    if (!sLabel || !pbOutput || !cbOutput)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    if (Master->Kind == NspKeySecret && Master->Stage == NspStageExporter)
        return NspExporter13(Master, sLabel, pbContextValue, pbContextValue ? cbContextValue : 0, pbOutput, cbOutput);
    if (Master->Kind != NspKeyMaster)
        return NTE_INVALID_HANDLE;
    if (!pbRandoms || cbRandoms != 2 * NSP_RANDOM_SIZE)
        return NTE_INVALID_PARAMETER;

    SeedSize = cbRandoms + (pbContextValue ? 2 + cbContextValue : 0);
    Seed = NspAlloc(SeedSize);
    if (!Seed)
        return NTE_NO_MEMORY;
    CopyMemory(Seed, pbRandoms, cbRandoms);
    if (pbContextValue)
    {
        Seed[cbRandoms] = (BYTE)(cbContextValue >> 8);
        Seed[cbRandoms + 1] = (BYTE)cbContextValue;
        CopyMemory(Seed + cbRandoms + 2, pbContextValue, cbContextValue);
    }

    NspPrf(Master->Protocol, NspSuitePrf(Master->Suite, Master->Protocol), Master->Secret, Master->SecretSize,
           (PCBYTE)sLabel, strlen(sLabel), Seed, SeedSize, pbOutput, cbOutput);
    NspFree(Seed);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspComputeEapKeyBlock(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_reads_bytes_(cbRandoms) PBYTE pbRandoms,
    _In_ DWORD cbRandoms,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Master = NspKey(hMasterKey);
    PCSTR Label;

    if (!NspProvider(hSslProvider) || !Master || Master->Kind != NspKeyMaster)
        return NTE_INVALID_HANDLE;
    if (!pbRandoms || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SSL_EAP_PRF_FIELD)
        return NTE_BAD_FLAGS;

    switch (dwFlags & NCRYPT_SSL_EAP_PRF_FIELD)
    {
        case NCRYPT_SSL_EAP_ID:
            Label = "client EAP encryption";
            break;
        case NCRYPT_SSL_EAP_TTLSV0_ID:
            Label = "ttls keying material";
            break;
        case NCRYPT_SSL_EAP_TTLSV0_CHLNG_ID:
            Label = "ttls challenge";
            break;
        case NCRYPT_SSL_EAP_FAST_ID:
            Label = "key expansion";
            break;
        default:
            return NTE_BAD_FLAGS;
    }

    *pcbResult = cbOutput;
    if (!pbOutput)
        return ERROR_SUCCESS;

    NspPrf(Master->Protocol, NspSuitePrf(Master->Suite, Master->Protocol), Master->Secret, Master->SecretSize,
           (PCBYTE)Label, strlen(Label), pbRandoms, cbRandoms, pbOutput, cbOutput);
    return ERROR_SUCCESS;
}
