/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Private definitions
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#pragma once

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <sslprovider.h>
#include <symcrypt.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

/* Object tags. Every handle points at an NSP_HEADER. */
#define NSP_TAG_PROVIDER    0x5050534E
#define NSP_TAG_HASH        0x4850534E
#define NSP_TAG_KEY         0x4B50534E

#define NSP_MAX_HASH        64
#define NSP_MASTER_SIZE     48
#define NSP_RANDOM_SIZE     32
#define NSP_GCM_EXPLICIT    8
#define NSP_AEAD_TAG        16
#define NSP_TLS13_IV        12
#define NSP_MAX_PLAINTEXT   16384
#define NSP_HEADER_SIZE     5

#define NSP_TLS1_0          0x0301
#define NSP_TLS1_1          0x0302
#define NSP_TLS1_2          0x0303
#define NSP_TLS1_3          0x0304

/* Protocol bits used by the suite table */
#define NSP_MASK_TLS1_0     0x000000C0
#define NSP_MASK_TLS1_1     0x00000300
#define NSP_MASK_TLS1_2     0x00000C00
#define NSP_MASK_TLS1_3     0x00003000
#define NSP_MASK_SSL3       0x00000030
#define NSP_MASK_DTLS1_0    0x00030000
#define NSP_MASK_DTLS1_2    0x000C0000

/* Exchange identifiers reported for each suite */
#define NSP_EXCH_RSA        0x00030001
#define NSP_EXCH_DH         0x00030002
#define NSP_EXCH_ECDH       0x0003000A

typedef enum _NSP_HASH_ID
{
    NspHashNone = 0,
    NspHashMd5,
    NspHashSha1,
    NspHashSha256,
    NspHashSha384,
    NspHashSha512,
    NspHashMd5Sha1
} NSP_HASH_ID;

typedef enum _NSP_BULK
{
    NspBulkNull = 0,
    NspBulkAesCbc,
    NspBulkRc4,
    NspBulkDesCbc,
    NspBulk3DesCbc,
    NspBulkAesGcm,
    NspBulkChaCha
} NSP_BULK;

typedef enum _NSP_KX
{
    NspKxNone = 0,
    NspKxRsa,
    NspKxDh,
    NspKxEcdh,
    NspKxPsk
} NSP_KX;

typedef struct _NSP_SUITE
{
    ULONG Protocols;
    USHORT Id;
    PCWSTR Name;
    PCWSTR Cipher;
    ALG_ID CipherAlg;
    ULONG CipherBits;
    ULONG KeyBytes;
    ULONG BlockSize;
    NSP_BULK Bulk;
    PCWSTR Hash;
    ALG_ID HashAlg;
    ULONG HashBytes;
    NSP_HASH_ID MacHash;
    PCWSTR Exchange;
    ULONG ExchangeId;
    ULONG MinExchange;
    ULONG MaxExchange;
    NSP_KX Kx;
    PCWSTR Certificate;
    BOOLEAN Export;
    NSP_HASH_ID PrfHash;
} NSP_SUITE, *PNSP_SUITE;
typedef const NSP_SUITE *PCNSP_SUITE;

typedef struct _NSP_HEADER
{
    ULONG Size;
    ULONG Tag;
} NSP_HEADER, *PNSP_HEADER;

typedef struct _NSP_PROVIDER
{
    NSP_HEADER Header;
    ULONG Flags;
} NSP_PROVIDER, *PNSP_PROVIDER;

/* Running transcript hash. Below TLS 1.2 it is MD5 and SHA-1 side by side. */
typedef struct _NSP_HASH
{
    NSP_HEADER Header;
    ULONG Protocol;
    NSP_HASH_ID Id;
    SYMCRYPT_HASH_STATE State;
    SYMCRYPT_HASH_STATE Second;
} NSP_HASH, *PNSP_HASH;

typedef enum _NSP_KEY_KIND
{
    NspKeyPrivate = 1,
    NspKeyEcc,
    NspKeyRsaPublic,
    NspKeyPreMaster,
    NspKeyMaster,
    NspKeyRecord,
    NspKeySecret,
    NspKeyPsk,
    NspKeyTicket
} NSP_KEY_KIND;

/* TLS 1.3 key schedule stages */
typedef enum _NSP_STAGE
{
    NspStageEarly = 1,
    NspStageHandshake = 2,
    NspStageMaster = 3,
    NspStageTraffic = 4,
    NspStageWrite = 5,
    NspStageExporter = 6,
    NspStageResumption = 7,
    NspStageBinder = 8
} NSP_STAGE;

typedef enum _NSP_PRIVATE_TYPE
{
    NspPrivateNcrypt = 1,
    NspPrivateCapi
} NSP_PRIVATE_TYPE;

/* Key bound to a credential certificate */
typedef struct _NSP_PRIVATE
{
    NSP_PRIVATE_TYPE Type;
    ULONG Algorithm;
    NCRYPT_KEY_HANDLE Ncrypt;
    HCRYPTPROV Prov;
    HCRYPTPROV HashProv;
    DWORD KeySpec;
    BOOLEAN FreeProv;
    PSYMCRYPT_RSAKEY Soft;
} NSP_PRIVATE, *PNSP_PRIVATE;

/* Bulk cipher and MAC state for one direction */
typedef struct _NSP_RECORD
{
    PCSYMCRYPT_MAC Mac;
    ULONG MacSize;
    SYMCRYPT_MAC_EXPANDED_KEY MacKey;
    SYMCRYPT_MAC_STATE MacState;
    union
    {
        SYMCRYPT_GCM_EXPANDED_KEY Gcm;
        SYMCRYPT_AES_EXPANDED_KEY Aes;
        SYMCRYPT_DES_EXPANDED_KEY Des;
        SYMCRYPT_3DES_EXPANDED_KEY TripleDes;
        SYMCRYPT_RC4_STATE Rc4;
        BYTE Raw[32];
    } Cipher;
    BYTE Iv[NSP_TLS13_IV];
    BYTE Chain[16];
} NSP_RECORD, *PNSP_RECORD;

typedef struct _NSP_KEY
{
    NSP_HEADER Header;
    NSP_KEY_KIND Kind;
    ULONG Protocol;
    PCNSP_SUITE Suite;
    NSP_STAGE Stage;
    ULONG SecretSize;
    BYTE Secret[NSP_MAX_HASH];
    USHORT Group;
    PSYMCRYPT_ECKEY Ecc;
    PSYMCRYPT_RSAKEY Rsa;
    NSP_PRIVATE Private;
    PNSP_RECORD Record;
    BYTE TicketName[16];
    BYTE TicketMac[32];
} NSP_KEY, *PNSP_KEY;

/* main.c */
_Ret_maybenull_
PVOID
NspAlloc(
    _In_ SIZE_T Size);

VOID
NspFree(
    _In_opt_ PVOID Buffer);

VOID
NspFreeSecure(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Size);

PNSP_PROVIDER
NspProvider(
    _In_ NCRYPT_PROV_HANDLE Handle);

PNSP_KEY
NspKey(
    _In_ NCRYPT_KEY_HANDLE Handle);

PNSP_HASH
NspHashObject(
    _In_ NCRYPT_HASH_HANDLE Handle);

_Ret_maybenull_
PNSP_KEY
NspNewKey(
    _In_ NSP_KEY_KIND Kind,
    _In_ ULONG Protocol,
    _In_opt_ PCNSP_SUITE Suite);

VOID
NspDeleteKey(
    _In_ PNSP_KEY Key);

/* env.c */
BOOLEAN
NspRandom(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ SIZE_T Size);

/* suites.c */
PCNSP_SUITE
NspFindSuite(
    _In_ ULONG Protocol,
    _In_ ULONG Id);

ULONG
NspProtocolMask(
    _In_ ULONG Protocol);

ULONG
NspSuiteCount(VOID);

PCNSP_SUITE
NspSuiteAt(
    _In_ ULONG Index);

NSP_HASH_ID
NspSuitePrf(
    _In_ PCNSP_SUITE Suite,
    _In_ ULONG Protocol);

PCWSTR
NspSuitePrfName(
    _In_ PCNSP_SUITE Suite);

PCSYMCRYPT_HASH
NspHashAlgorithm(
    _In_ NSP_HASH_ID Id);

PCSYMCRYPT_MAC
NspMacAlgorithm(
    _In_ NSP_HASH_ID Id);

ULONG
NspHashSize(
    _In_ NSP_HASH_ID Id);

NSP_HASH_ID
NspHashFromName(
    _In_opt_ PCWSTR Name);

/* hash.c */
SECURITY_STATUS
NspHashValue(
    _In_ PNSP_HASH Hash,
    _Out_writes_bytes_(NSP_MAX_HASH * 2) PBYTE Value,
    _Out_ PULONG Size);

/* keys.c */
PSYMCRYPT_ECURVE
NspCurve(
    _In_ USHORT Group);

VOID
NspCurvesFree(VOID);

SECURITY_STATUS
NspAgree(
    _In_ PNSP_KEY Private,
    _In_ PNSP_KEY Public,
    _Out_writes_bytes_(132) PBYTE Secret,
    _Out_ PULONG SecretSize);

VOID
NspPrivateClose(
    _Inout_ PNSP_PRIVATE Private);

SECURITY_STATUS
NspPrivateDecrypt(
    _In_ PNSP_PRIVATE Private,
    _In_reads_bytes_(Size) PBYTE Data,
    _In_ ULONG Size,
    _Out_writes_bytes_(OutMax) PBYTE Out,
    _In_ ULONG OutMax,
    _Out_ PULONG OutSize);

/* tls12.c */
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
    _In_ SIZE_T OutSize);

/* tls13.c */
VOID
NspExpandLabel(
    _In_ NSP_HASH_ID Hash,
    _In_reads_bytes_(SecretSize) PCBYTE Secret,
    _In_ ULONG SecretSize,
    _In_z_ PCSTR Label,
    _In_reads_bytes_opt_(ContextSize) PCBYTE Context,
    _In_ ULONG ContextSize,
    _Out_writes_bytes_(OutSize) PBYTE Out,
    _In_ ULONG OutSize);

SECURITY_STATUS
NspFinished13(
    _In_ PNSP_KEY Secret,
    _In_ PNSP_HASH Hash,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput);

SECURITY_STATUS
NspExporter13(
    _In_ PNSP_KEY Exporter,
    _In_z_ PCSTR Label,
    _In_reads_bytes_opt_(ContextSize) PCBYTE Context,
    _In_ ULONG ContextSize,
    _Out_writes_bytes_(OutSize) PBYTE Out,
    _In_ ULONG OutSize);

/* record.c */
SECURITY_STATUS
NspRecordSetup(
    _Inout_ PNSP_KEY Key,
    _In_reads_bytes_opt_(MacSize) PCBYTE MacKey,
    _In_ ULONG MacSize,
    _In_reads_bytes_(Key->Suite->KeyBytes) PCBYTE CipherKey,
    _In_reads_bytes_opt_(IvSize) PCBYTE Iv,
    _In_ ULONG IvSize);

VOID
NspRecordFree(
    _Inout_ PNSP_KEY Key);

/* Provider interface entry points */

/* info.c */
SECURITY_STATUS
WINAPI
NspEnumCipherSuites(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ NCRYPT_SSL_CIPHER_SUITE **ppCipherSuite,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspGetKeyProperty(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspGetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput,
    _Inout_opt_ PVOID *ppEnumState,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspLookupCipherSuiteInfo(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_ NCRYPT_SSL_CIPHER_SUITE *pCipherSuite,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspLookupCipherLengths(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_writes_bytes_(cbCipherLengths) NCRYPT_SSL_CIPHER_LENGTHS *pCipherLengths,
    _In_ DWORD cbCipherLengths,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspGetCipherSuitePRFHashAlgorithm(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_writes_(NCRYPT_SSL_MAX_NAME_SIZE) LPWSTR szPRFHash,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspEnumEccCurves(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ DWORD *pEccCurveCount,
    _Outptr_ NCRYPT_SSL_ECC_CURVE **ppEccCurve,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspEnumCipherSuitesEx(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ PVOID *ppCipherSuite,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspEnumGroups(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ DWORD *pdwGroupCount,
    _Outptr_ PVOID *ppGroups,
    _In_ DWORD dwFlags);

/* hash.c */
SECURITY_STATUS
WINAPI
NspComputeClientAuthHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ LPCWSTR pszAlgId,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspCreateHandshakeHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspHashHandshake(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspCreateClientAuthHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ LPCWSTR pszHashAlgId,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspComputeSessionHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ DWORD dwProtocol,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspDuplicateTranscriptHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_HASH_HANDLE hTranscriptHash,
    _Out_ NCRYPT_HASH_HANDLE *phDuplicateHash,
    _In_ DWORD dwFlags);

/* keys.c */
SECURITY_STATUS
WINAPI
NspCreateEphemeralKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phEphemeralKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _In_ DWORD dwKeyBitLen,
    _In_reads_bytes_opt_(cbParams) PBYTE pbParams,
    _In_ DWORD cbParams,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExportKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszBlobType,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspImportKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszBlobType,
    _In_reads_bytes_(cbKeyBlob) PBYTE pbKeyBlob,
    _In_ DWORD cbKeyBlob,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspOpenPrivateKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phPrivateKey,
    _In_ PCCERT_CONTEXT pCertContext,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspSignHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspVerifySignature(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _In_ DWORD dwFlags);

/* tls12.c */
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
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspComputeFinishedHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _In_ DWORD dwFlags);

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
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspGenerateSessionKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _Out_ NCRYPT_KEY_HANDLE *phReadKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey,
    _In_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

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
    _In_ DWORD dwFlags);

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
    _In_ DWORD dwFlags);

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
    _In_ DWORD dwFlags);

/* tls13.c */
SECURITY_STATUS
WINAPI
NspExtractEarlyKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPreSharedKey,
    _Out_ NCRYPT_KEY_HANDLE *phEarlyKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExtractHandshakeKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phHandshakeKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExtractMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hHandshakeKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandTrafficKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_opt_ NCRYPT_KEY_HANDLE *phClientTrafficKey,
    _Out_opt_ NCRYPT_KEY_HANDLE *phServerTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandWriteKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandExporterMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phExporterMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandResumptionMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phResumptionMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandBinderKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phBinderKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandPreSharedKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hResumptionMasterKey,
    _In_reads_bytes_(cbTicketNonce) PBYTE pbTicketNonce,
    _In_ DWORD cbTicketNonce,
    _Out_ NCRYPT_KEY_HANDLE *phPreSharedKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspExpandNextGenTrafficKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phNewTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

/* record.c */
SECURITY_STATUS
WINAPI
NspDecryptPacket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspEncryptPacket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwContentType,
    _In_ DWORD dwFlags);

/* ticket.c */
SECURITY_STATUS
WINAPI
NspDeriveSessionTicketKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwKeyType,
    _In_reads_bytes_(cbKeyName) PBYTE pbKeyName,
    _In_ DWORD cbKeyName,
    _In_reads_bytes_(cbKeyMaterial) PBYTE pbKeyMaterial,
    _In_ DWORD cbKeyMaterial,
    _Out_ NCRYPT_KEY_HANDLE *phTicketKey,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspGetSessionTicketProtectionHeaderSize(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwReserved,
    _Out_ DWORD *pcbHeader,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspProtectSessionTicket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput,
    _In_ DWORD dwFlags);

SECURITY_STATUS
WINAPI
NspUnprotectSessionTicket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput,
    _In_ DWORD dwFlags);
