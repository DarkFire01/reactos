/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TLS 1.3 key schedule
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

#define NSP_BINDER_EXTERNAL     0x00000001
#define NSP_BINDER_RESUMPTION   0x00000002

/* HKDF-Expand-Label from RFC 8446 section 7.1 */
VOID
NspExpandLabel(
    _In_ NSP_HASH_ID Hash,
    _In_reads_bytes_(SecretSize) PCBYTE Secret,
    _In_ ULONG SecretSize,
    _In_z_ PCSTR Label,
    _In_reads_bytes_opt_(ContextSize) PCBYTE Context,
    _In_ ULONG ContextSize,
    _Out_writes_bytes_(OutSize) PBYTE Out,
    _In_ ULONG OutSize)
{
    static const CHAR Prefix[] = "tls13 ";
    SYMCRYPT_HKDF_EXPANDED_KEY Expanded;
    BYTE Info[2 + 1 + 255 + 1 + 255];
    SIZE_T LabelSize = strlen(Label);
    SIZE_T Pos = 0;

    if (LabelSize > 255 - (sizeof(Prefix) - 1))
        LabelSize = 255 - (sizeof(Prefix) - 1);
    if (ContextSize > 255)
        ContextSize = 255;

    Info[Pos++] = (BYTE)(OutSize >> 8);
    Info[Pos++] = (BYTE)OutSize;
    Info[Pos++] = (BYTE)(sizeof(Prefix) - 1 + LabelSize);
    CopyMemory(&Info[Pos], Prefix, sizeof(Prefix) - 1);
    Pos += sizeof(Prefix) - 1;
    CopyMemory(&Info[Pos], Label, LabelSize);
    Pos += LabelSize;
    Info[Pos++] = (BYTE)ContextSize;
    if (ContextSize)
        CopyMemory(&Info[Pos], Context, ContextSize);
    Pos += ContextSize;

    SymCryptHkdfPrkExpandKey(&Expanded, NspMacAlgorithm(Hash), Secret, SecretSize);
    SymCryptHkdfDerive(&Expanded, Info, Pos, Out, OutSize);
    SecureZeroMemory(&Expanded, sizeof(Expanded));
}

static
NSP_HASH_ID
NspScheduleHash(
    _In_ PCNSP_SUITE Suite)
{
    return NspSuitePrf(Suite, NSP_TLS1_3);
}

/* Validates a key that carries one step of the 1.3 schedule */
static
PNSP_KEY
NspSchedule(
    _In_ NCRYPT_KEY_HANDLE Handle)
{
    PNSP_KEY Key = NspKey(Handle);

    if (!Key || Key->Kind != NspKeySecret || Key->Protocol != NSP_TLS1_3 || !Key->Suite)
        return NULL;
    return Key;
}

static
SECURITY_STATUS
NspNewSecret(
    _In_ PNSP_KEY Base,
    _In_ NSP_STAGE Stage,
    _Out_ PNSP_KEY *Result)
{
    PNSP_KEY Key = NspNewKey(NspKeySecret, NSP_TLS1_3, Base->Suite);

    *Result = NULL;
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Stage = Stage;
    Key->SecretSize = NspHashSize(NspScheduleHash(Base->Suite));
    *Result = Key;
    return ERROR_SUCCESS;
}

/* Derive-Secret(Base, Label, Transcript) into a new schedule key */
static
SECURITY_STATUS
NspDeriveSecret(
    _In_ PNSP_KEY Base,
    _In_z_ PCSTR Label,
    _In_reads_bytes_(DigestSize) PCBYTE Digest,
    _In_ ULONG DigestSize,
    _In_ NSP_STAGE Stage,
    _Out_ NCRYPT_KEY_HANDLE *Result)
{
    PNSP_KEY Key;
    SECURITY_STATUS Status;

    Status = NspNewSecret(Base, Stage, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;

    NspExpandLabel(NspScheduleHash(Base->Suite), Base->Secret, Base->SecretSize, Label,
                   Digest, DigestSize, Key->Secret, Key->SecretSize);
    *Result = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

static
VOID
NspEmptyDigest(
    _In_ NSP_HASH_ID Hash,
    _Out_writes_bytes_(NSP_MAX_HASH) PBYTE Digest)
{
    SymCryptHash(NspHashAlgorithm(Hash), NULL, 0, Digest, NspHashSize(Hash));
}

/* Transcript digest, which must use the suite hash */
static
SECURITY_STATUS
NspTranscript(
    _In_ PNSP_KEY Base,
    _In_ NCRYPT_HASH_HANDLE Handle,
    _Out_writes_bytes_(NSP_MAX_HASH * 2) PBYTE Digest,
    _Out_ PULONG DigestSize)
{
    PNSP_HASH Hash = NspHashObject(Handle);

    *DigestSize = 0;
    if (!Hash)
        return NTE_INVALID_HANDLE;
    if (Hash->Id != NspScheduleHash(Base->Suite))
        return NTE_INVALID_PARAMETER;
    return NspHashValue(Hash, Digest, DigestSize);
}

/* HKDF-Extract(Salt = Derive-Secret(Base, "derived", ""), Ikm) */
static
VOID
NspExtractNext(
    _In_ PNSP_KEY Base,
    _In_reads_bytes_(IkmSize) PCBYTE Ikm,
    _In_ ULONG IkmSize,
    _Inout_ PNSP_KEY Key)
{
    NSP_HASH_ID Hash = NspScheduleHash(Base->Suite);
    BYTE Empty[NSP_MAX_HASH];
    BYTE Salt[NSP_MAX_HASH];

    NspEmptyDigest(Hash, Empty);
    NspExpandLabel(Hash, Base->Secret, Base->SecretSize, "derived", Empty, NspHashSize(Hash),
                   Salt, NspHashSize(Hash));
    SymCryptHkdfExtractPrk(NspMacAlgorithm(Hash), Ikm, IkmSize, Salt, NspHashSize(Hash),
                           Key->Secret, Key->SecretSize);
    SecureZeroMemory(Salt, sizeof(Salt));
}

SECURITY_STATUS
WINAPI
NspExtractEarlyKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPreSharedKey,
    _Out_ NCRYPT_KEY_HANDLE *phEarlyKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    PNSP_KEY Psk = NULL;
    PNSP_KEY Key;
    NSP_HASH_ID Hash;
    BYTE Zero[NSP_MAX_HASH];
    PCBYTE Ikm;
    ULONG IkmSize;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phEarlyKey || dwProtocol != NSP_TLS1_3 || !Suite)
        return NTE_INVALID_PARAMETER;

    Hash = NspScheduleHash(Suite);
    ZeroMemory(Zero, sizeof(Zero));
    Ikm = Zero;
    IkmSize = NspHashSize(Hash);

    if (hPreSharedKey)
    {
        Psk = NspKey(hPreSharedKey);
        if (!Psk || Psk->Kind != NspKeyPsk)
            return NTE_INVALID_HANDLE;

        /* A resumption PSK must be at least as long as the suite hash */
        if (Psk->Suite && Psk->SecretSize < NspHashSize(Hash))
            return NTE_INVALID_HANDLE;
        Ikm = Psk->Secret;
        IkmSize = Psk->Suite ? NspHashSize(Hash) : Psk->SecretSize;
    }

    Key = NspNewKey(NspKeySecret, NSP_TLS1_3, Suite);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Stage = NspStageEarly;
    Key->SecretSize = NspHashSize(Hash);

    /* Early Secret = HKDF-Extract(0, PSK) */
    SymCryptHkdfExtractPrk(NspMacAlgorithm(Hash), Ikm, IkmSize, Zero, NspHashSize(Hash),
                           Key->Secret, Key->SecretSize);
    *phEarlyKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExtractHandshakeKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phHandshakeKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Early = NspSchedule(hEarlyKey);
    PNSP_KEY Private = NspKey(hPrivateKey);
    PNSP_KEY Public = NspKey(hPublicKey);
    PNSP_KEY Key;
    BYTE Shared[132];
    ULONG SharedSize;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Early)
        return NTE_INVALID_HANDLE;
    if (!Private || !Public)
        return NTE_INVALID_PARAMETER;
    if (Private->Kind != Public->Kind)
        return NTE_INVALID_PARAMETER;
    if (!phHandshakeKey)
        return NTE_INVALID_PARAMETER;
    if (Early->Stage != NspStageEarly)
        return NTE_INVALID_PARAMETER;
    if (Private->Kind != NspKeyEcc)
        return NTE_NOT_SUPPORTED;

    Status = NspAgree(Private, Public, Shared, &SharedSize);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = NspNewSecret(Early, NspStageHandshake, &Key);
    if (Status == ERROR_SUCCESS)
    {
        /* Handshake Secret = HKDF-Extract(Derive-Secret(Early, "derived", ""), (EC)DHE) */
        NspExtractNext(Early, Shared, SharedSize, Key);
        *phHandshakeKey = (NCRYPT_KEY_HANDLE)Key;
    }
    SecureZeroMemory(Shared, sizeof(Shared));
    return Status;
}

SECURITY_STATUS
WINAPI
NspExtractMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hHandshakeKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Handshake = NspSchedule(hHandshakeKey);
    PNSP_KEY Key;
    BYTE Zero[NSP_MAX_HASH];
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Handshake)
        return NTE_INVALID_HANDLE;
    if (!phMasterKey || Handshake->Stage != NspStageHandshake)
        return NTE_INVALID_PARAMETER;

    Status = NspNewSecret(Handshake, NspStageMaster, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;

    ZeroMemory(Zero, sizeof(Zero));
    NspExtractNext(Handshake, Zero, Key->SecretSize, Key);
    *phMasterKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExpandTrafficKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_opt_ NCRYPT_KEY_HANDLE *phClientTrafficKey,
    _Out_opt_ NCRYPT_KEY_HANDLE *phServerTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Base = NspSchedule(hBaseKey);
    NCRYPT_KEY_HANDLE Client = 0;
    BYTE Digest[NSP_MAX_HASH * 2];
    ULONG DigestSize;
    PCSTR ClientLabel;
    PCSTR ServerLabel = NULL;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Base || !NspHashObject(hHashValue))
        return NTE_INVALID_HANDLE;
    if (!phClientTrafficKey && !phServerTrafficKey)
        return NTE_INVALID_PARAMETER;

    switch (Base->Stage)
    {
        case NspStageEarly:
            /* Only the client sends early data */
            if (phServerTrafficKey)
                return NTE_INVALID_PARAMETER;
            ClientLabel = "c e traffic";
            break;

        case NspStageHandshake:
            ClientLabel = "c hs traffic";
            ServerLabel = "s hs traffic";
            break;

        case NspStageMaster:
            ClientLabel = "c ap traffic";
            ServerLabel = "s ap traffic";
            break;

        default:
            return NTE_INVALID_PARAMETER;
    }

    Status = NspTranscript(Base, hHashValue, Digest, &DigestSize);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (phClientTrafficKey)
    {
        Status = NspDeriveSecret(Base, ClientLabel, Digest, DigestSize, NspStageTraffic, &Client);
        if (Status != ERROR_SUCCESS)
            return Status;
    }
    if (phServerTrafficKey)
    {
        Status = NspDeriveSecret(Base, ServerLabel, Digest, DigestSize, NspStageTraffic, phServerTrafficKey);
        if (Status != ERROR_SUCCESS)
        {
            if (Client)
                NspDeleteKey((PNSP_KEY)Client);
            return Status;
        }
    }
    if (phClientTrafficKey)
        *phClientTrafficKey = Client;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExpandWriteKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Base = NspSchedule(hBaseTrafficKey);
    NSP_HASH_ID Hash;
    PNSP_KEY Key;
    BYTE Write[32];
    BYTE Iv[NSP_TLS13_IV];
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!Base || !phWriteKey || Base->Suite->KeyBytes > sizeof(Write))
        return NTE_INVALID_PARAMETER;

    Key = NspNewKey(NspKeyRecord, NSP_TLS1_3, Base->Suite);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Stage = NspStageWrite;

    Hash = NspScheduleHash(Base->Suite);
    NspExpandLabel(Hash, Base->Secret, Base->SecretSize, "key", NULL, 0, Write, Base->Suite->KeyBytes);
    NspExpandLabel(Hash, Base->Secret, Base->SecretSize, "iv", NULL, 0, Iv, sizeof(Iv));

    Status = NspRecordSetup(Key, NULL, 0, Write, Iv, sizeof(Iv));
    SecureZeroMemory(Write, sizeof(Write));
    SecureZeroMemory(Iv, sizeof(Iv));
    if (Status != ERROR_SUCCESS)
    {
        NspDeleteKey(Key);
        return Status;
    }

    *phWriteKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExpandExporterMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phExporterMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Base = NspSchedule(hBaseKey);
    BYTE Digest[NSP_MAX_HASH * 2];
    ULONG DigestSize;
    PCSTR Label;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Base || !NspHashObject(hHashValue))
        return NTE_INVALID_HANDLE;
    if (!phExporterMasterKey)
        return NTE_INVALID_PARAMETER;

    if (Base->Stage == NspStageEarly)
        Label = "e exp master";
    else if (Base->Stage == NspStageMaster)
        Label = "exp master";
    else
        return NTE_INVALID_PARAMETER;

    Status = NspTranscript(Base, hHashValue, Digest, &DigestSize);
    if (Status != ERROR_SUCCESS)
        return Status;
    return NspDeriveSecret(Base, Label, Digest, DigestSize, NspStageExporter, phExporterMasterKey);
}

SECURITY_STATUS
WINAPI
NspExpandResumptionMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phResumptionMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Base = NspSchedule(hBaseKey);
    BYTE Digest[NSP_MAX_HASH * 2];
    ULONG DigestSize;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Base || !NspHashObject(hHashValue))
        return NTE_INVALID_HANDLE;
    if (!phResumptionMasterKey || Base->Stage != NspStageMaster)
        return NTE_INVALID_PARAMETER;

    Status = NspTranscript(Base, hHashValue, Digest, &DigestSize);
    if (Status != ERROR_SUCCESS)
        return Status;
    return NspDeriveSecret(Base, "res master", Digest, DigestSize, NspStageResumption, phResumptionMasterKey);
}

SECURITY_STATUS
WINAPI
NspExpandBinderKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phBinderKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Early = NspSchedule(hEarlyKey);
    BYTE Empty[NSP_MAX_HASH];
    NSP_HASH_ID Hash;
    PCSTR Label;

    UNREFERENCED_PARAMETER(pParameterList);

    if (!NspProvider(hSslProvider) || !Early)
        return NTE_INVALID_HANDLE;
    if (!phBinderKey)
        return NTE_INVALID_PARAMETER;
    if (Early->Stage != NspStageEarly)
        return NTE_INVALID_HANDLE;

    if (dwFlags == NSP_BINDER_EXTERNAL)
        Label = "ext binder";
    else if (dwFlags == NSP_BINDER_RESUMPTION)
        Label = "res binder";
    else
        return NTE_BAD_FLAGS;

    Hash = NspScheduleHash(Early->Suite);
    NspEmptyDigest(Hash, Empty);
    return NspDeriveSecret(Early, Label, Empty, NspHashSize(Hash), NspStageBinder, phBinderKey);
}

SECURITY_STATUS
WINAPI
NspExpandPreSharedKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hResumptionMasterKey,
    _In_reads_bytes_(cbTicketNonce) PBYTE pbTicketNonce,
    _In_ DWORD cbTicketNonce,
    _Out_ NCRYPT_KEY_HANDLE *phPreSharedKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Base = NspSchedule(hResumptionMasterKey);
    PNSP_KEY Key;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Base)
        return NTE_INVALID_HANDLE;
    if (!phPreSharedKey || Base->Stage != NspStageResumption)
        return NTE_INVALID_PARAMETER;
    if (!pbTicketNonce && cbTicketNonce)
        return NTE_INVALID_PARAMETER;
    if (cbTicketNonce > 255)
        return NTE_INVALID_PARAMETER;

    Key = NspNewKey(NspKeyPsk, NSP_TLS1_3, Base->Suite);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->SecretSize = Base->SecretSize;

    /* PSK = HKDF-Expand-Label(resumption_master_secret, "resumption", nonce, Hash.length) */
    NspExpandLabel(NspScheduleHash(Base->Suite), Base->Secret, Base->SecretSize, "resumption",
                   pbTicketNonce, cbTicketNonce, Key->Secret, Key->SecretSize);
    *phPreSharedKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExpandNextGenTrafficKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phNewTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Base = NspSchedule(hTrafficKey);
    PNSP_KEY Key;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Base)
        return NTE_INVALID_HANDLE;
    if (!phNewTrafficKey || Base->Stage != NspStageTraffic)
        return NTE_INVALID_PARAMETER;

    Status = NspNewSecret(Base, NspStageTraffic, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;

    NspExpandLabel(NspScheduleHash(Base->Suite), Base->Secret, Base->SecretSize, "traffic upd",
                   NULL, 0, Key->Secret, Key->SecretSize);
    *phNewTrafficKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

/* Finished and PSK binder values: HMAC(finished_key, Transcript-Hash) */
SECURITY_STATUS
NspFinished13(
    _In_ PNSP_KEY Secret,
    _In_ PNSP_HASH Hash,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput)
{
    NSP_HASH_ID Id = NspScheduleHash(Secret->Suite);
    SYMCRYPT_MAC_EXPANDED_KEY MacKey;
    SYMCRYPT_MAC_STATE MacState;
    PCSYMCRYPT_MAC Mac = NspMacAlgorithm(Id);
    BYTE FinishedKey[NSP_MAX_HASH];
    BYTE Digest[NSP_MAX_HASH * 2];
    ULONG DigestSize;

    if (Secret->Stage != NspStageTraffic && Secret->Stage != NspStageBinder)
        return NTE_INVALID_HANDLE;
    if (Hash->Id != Id)
        return NTE_INVALID_PARAMETER;
    if (cbOutput != NspHashSize(Id))
        return NTE_INVALID_PARAMETER;

    NspHashValue(Hash, Digest, &DigestSize);
    NspExpandLabel(Id, Secret->Secret, Secret->SecretSize, "finished", NULL, 0,
                   FinishedKey, NspHashSize(Id));

    Mac->expandKeyFunc(&MacKey, FinishedKey, NspHashSize(Id));
    Mac->initFunc(&MacState, &MacKey);
    Mac->appendFunc(&MacState, Digest, DigestSize);
    Mac->resultFunc(&MacState, pbOutput);

    SecureZeroMemory(FinishedKey, sizeof(FinishedKey));
    SecureZeroMemory(&MacKey, sizeof(MacKey));
    SecureZeroMemory(&MacState, sizeof(MacState));
    return ERROR_SUCCESS;
}

/* TLS-Exporter from RFC 8446 section 7.5 */
SECURITY_STATUS
NspExporter13(
    _In_ PNSP_KEY Exporter,
    _In_z_ PCSTR Label,
    _In_reads_bytes_opt_(ContextSize) PCBYTE Context,
    _In_ ULONG ContextSize,
    _Out_writes_bytes_(OutSize) PBYTE Out,
    _In_ ULONG OutSize)
{
    NSP_HASH_ID Hash = NspScheduleHash(Exporter->Suite);
    BYTE Empty[NSP_MAX_HASH];
    BYTE Derived[NSP_MAX_HASH];
    BYTE ContextHash[NSP_MAX_HASH];
    ULONG Size = NspHashSize(Hash);

    if (OutSize > 255 * Size)
        return NTE_INVALID_PARAMETER;

    NspEmptyDigest(Hash, Empty);
    NspExpandLabel(Hash, Exporter->Secret, Exporter->SecretSize, Label, Empty, Size, Derived, Size);
    SymCryptHash(NspHashAlgorithm(Hash), Context, Context ? ContextSize : 0, ContextHash, Size);
    NspExpandLabel(Hash, Derived, Size, "exporter", ContextHash, Size, Out, OutSize);
    SecureZeroMemory(Derived, sizeof(Derived));
    return ERROR_SUCCESS;
}
