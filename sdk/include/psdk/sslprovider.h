/*
 * PROJECT:     ReactOS SDK
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CNG SSL protocol provider interface
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#ifndef _SSLPROVIDER_H_
#define _SSLPROVIDER_H_

#include <ncrypt.h>
#include <wincrypt.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MS_SCHANNEL_PROVIDER            L"Microsoft SSL Protocol Provider"

#define NCRYPT_SSL_INTERFACE_VERSION_1  BCRYPT_MAKE_INTERFACE_VERSION(1, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_2  BCRYPT_MAKE_INTERFACE_VERSION(2, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_3  BCRYPT_MAKE_INTERFACE_VERSION(3, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_4  BCRYPT_MAKE_INTERFACE_VERSION(4, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_5  BCRYPT_MAKE_INTERFACE_VERSION(5, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_6  BCRYPT_MAKE_INTERFACE_VERSION(6, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_7  BCRYPT_MAKE_INTERFACE_VERSION(7, 0)
#define NCRYPT_SSL_INTERFACE_VERSION_8  BCRYPT_MAKE_INTERFACE_VERSION(8, 0)
#define NCRYPT_SSL_INTERFACE_VERSION    NCRYPT_SSL_INTERFACE_VERSION_1

#define NCRYPT_SSL_CLIENT_FLAG          0x00000001
#define NCRYPT_SSL_SERVER_FLAG          0x00000002

#define NCRYPT_SSL_MAX_NAME_SIZE        64

#define NCRYPT_SSL_EAP_PRF_FIELD        0x000000FF
#define NCRYPT_SSL_EAP_ID               0x00000000
#define NCRYPT_SSL_EAP_TTLSV0_ID        0x00000001
#define NCRYPT_SSL_EAP_TTLSV0_CHLNG_ID  0x00000002
#define NCRYPT_SSL_EAP_FAST_ID          0x00000003

#define NCRYPT_SSL_CIPHER_LENGTHS_BLOCK_PADDING 0x00000001

#define SSL_ECCKEY_BLOB                 L"SSLECCKEYBLOB"
#define SSL_ECCPUBLIC_BLOB              L"SSLECCPUBLICBLOB"

typedef ULONG_PTR NCRYPT_SSL_HASH_HANDLE;

typedef struct _NCRYPT_SSL_CIPHER_SUITE
{
    DWORD dwProtocol;
    DWORD dwCipherSuite;
    DWORD dwBaseCipherSuite;
    WCHAR szCipherSuite[NCRYPT_SSL_MAX_NAME_SIZE];
    WCHAR szCipher[NCRYPT_SSL_MAX_NAME_SIZE];
    DWORD dwCipherLen;
    DWORD dwCipherBlockLen;
    WCHAR szHash[NCRYPT_SSL_MAX_NAME_SIZE];
    DWORD dwHashLen;
    WCHAR szExchange[NCRYPT_SSL_MAX_NAME_SIZE];
    DWORD dwMinExchangeLen;
    DWORD dwMaxExchangeLen;
    WCHAR szCertificate[NCRYPT_SSL_MAX_NAME_SIZE];
    DWORD dwKeyType;
} NCRYPT_SSL_CIPHER_SUITE, *PNCRYPT_SSL_CIPHER_SUITE;

typedef struct _NCRYPT_SSL_CIPHER_LENGTHS
{
    DWORD cbLength;
    DWORD dwHeaderLen;
    DWORD dwFixedTrailerLen;
    DWORD dwMaxFixedTrailerLen;
    DWORD dwFlags;
    DWORD dwMinPaddingLen;
    DWORD dwMaxPaddingLen;
} NCRYPT_SSL_CIPHER_LENGTHS, *PNCRYPT_SSL_CIPHER_LENGTHS;

typedef struct _NCRYPT_SSL_ECC_CURVE
{
    WCHAR szCurveName[255];
    WCHAR szOID[255];
    DWORD dwPublicKeyLength;
    DWORD dwCurveType;
    DWORD dwFlags;
} NCRYPT_SSL_ECC_CURVE, *PNCRYPT_SSL_ECC_CURVE;

/* Exported router entry points */

SECURITY_STATUS WINAPI SslChangeNotify(_In_ HANDLE hEvent, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslComputeClientAuthHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash, _In_ LPCWSTR pszAlgId, _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput, _Out_ DWORD *pcbResult, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslComputeEapKeyBlock(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_reads_bytes_(cbRandoms) PBYTE pbRandoms, _In_ DWORD cbRandoms, _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput, _Out_ DWORD *pcbResult, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslComputeFinishedHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash, _Out_writes_bytes_(cbOutput) PBYTE pbOutput, _In_ DWORD cbOutput, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslComputeSessionHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ DWORD dwProtocol, _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput, _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslCreateClientAuthHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite, _In_ LPCWSTR pszHashAlgId, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslCreateEphemeralKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ NCRYPT_KEY_HANDLE *phEphemeralKey,
    _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite, _In_ DWORD dwKeyType, _In_ DWORD dwKeyBitLen,
    _In_reads_bytes_opt_(cbParams) PBYTE pbParams, _In_ DWORD cbParams, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslCreateHandshakeHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslDecrementProviderReferenceCount(_In_ NCRYPT_PROV_HANDLE hSslProvider);

SECURITY_STATUS WINAPI SslDecryptPacket(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput, _In_ DWORD cbInput, _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput, _Out_ DWORD *pcbResult, _In_ ULONGLONG SequenceNumber, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslEncryptPacket(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput, _In_ DWORD cbInput, _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput, _Out_ DWORD *pcbResult, _In_ ULONGLONG SequenceNumber, _In_ DWORD dwContentType, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslEnumCipherSuites(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ NCRYPT_SSL_CIPHER_SUITE **ppCipherSuite, _Inout_ PVOID *ppEnumState, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslEnumCipherSuitesEx(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ PVOID *ppCipherSuite, _Inout_ PVOID *ppEnumState, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslEnumEccCurves(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ DWORD *pEccCurveCount,
    _Outptr_ NCRYPT_SSL_ECC_CURVE **ppEccCurve, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslEnumGroups(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ DWORD *pdwGroupCount,
    _Outptr_ PVOID *ppGroups, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslEnumProtocolProviders(_Out_ DWORD *pdwProviderCount, _Outptr_ NCryptProviderName **ppProviderList,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExportKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hKey, _In_ LPCWSTR pszBlobType,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput, _In_ DWORD cbOutput, _Out_ DWORD *pcbResult, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExportKeyingMaterial(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ PSTR sLabel, _In_reads_bytes_opt_(cbRandoms) PBYTE pbRandoms, _In_ DWORD cbRandoms,
    _In_reads_bytes_opt_(cbContextValue) PBYTE pbContextValue, _In_ WORD cbContextValue,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput, _In_ DWORD cbOutput, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslFreeBuffer(_In_ PVOID pvInput);

SECURITY_STATUS WINAPI SslFreeObject(_In_ NCRYPT_HANDLE hObject, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGenerateMasterKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey, _Out_ NCRYPT_KEY_HANDLE *phMasterKey, _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList, _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput, _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGeneratePreMasterKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _Out_ NCRYPT_KEY_HANDLE *phPremasterKey, _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite, _In_ PNCryptBufferDesc pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput, _In_ DWORD cbOutput, _Out_ DWORD *pcbResult, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGenerateSessionKeys(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _Out_ NCRYPT_KEY_HANDLE *phReadKey, _Out_ NCRYPT_KEY_HANDLE *phWriteKey, _In_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGetCipherSuitePRFHashAlgorithm(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite, _In_ DWORD dwKeyType, _Out_writes_(NCRYPT_SSL_MAX_NAME_SIZE) LPWSTR szPRFHash, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGetKeyProperty(_In_ NCRYPT_KEY_HANDLE hKey, _In_ LPCWSTR pszProperty, _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGetProviderProperty(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput, _Out_ DWORD *pcbOutput, _Inout_opt_ PVOID *ppEnumState, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslHashHandshake(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Inout_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_reads_bytes_(cbInput) PBYTE pbInput, _In_ DWORD cbInput, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslImportKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ NCRYPT_KEY_HANDLE *phKey, _In_ LPCWSTR pszBlobType,
    _In_reads_bytes_(cbKeyBlob) PBYTE pbKeyBlob, _In_ DWORD cbKeyBlob, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslImportMasterKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey, _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite, _In_ PNCryptBufferDesc pParameterList,
    _In_reads_bytes_(cbEncryptedKey) PBYTE pbEncryptedKey, _In_ DWORD cbEncryptedKey, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslIncrementProviderReferenceCount(_In_ NCRYPT_PROV_HANDLE hSslProvider);

SECURITY_STATUS WINAPI SslLookupCipherLengths(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType, _Out_writes_bytes_(cbCipherLengths) NCRYPT_SSL_CIPHER_LENGTHS *pCipherLengths, _In_ DWORD cbCipherLengths,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslLookupCipherSuiteInfo(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType, _Out_ NCRYPT_SSL_CIPHER_SUITE *pCipherSuite, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslOpenPrivateKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _Out_ NCRYPT_KEY_HANDLE *phPrivateKey,
    _In_ PCCERT_CONTEXT pCertContext, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslOpenProvider(_Out_ NCRYPT_PROV_HANDLE *phSslProvider, _In_opt_ LPCWSTR pszProviderName, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslSignHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue, _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature, _In_ DWORD cbSignature, _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslVerifySignature(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue, _In_ DWORD cbHashValue, _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature, _In_ DWORD dwFlags);

/* TLS 1.3 key schedule and session ticket entry points */

SECURITY_STATUS WINAPI SslExtractEarlyKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_opt_ NCRYPT_KEY_HANDLE hPreSharedKey,
    _Out_ NCRYPT_KEY_HANDLE *phEarlyKey, _In_ DWORD dwProtocol, _In_ DWORD dwCipherSuite, _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExtractHandshakeKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey, _In_ NCRYPT_KEY_HANDLE hEarlyKey, _Out_ NCRYPT_KEY_HANDLE *phHandshakeKey,
    _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExtractMasterKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hHandshakeKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey, _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandTrafficKeys(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue, _Out_ NCRYPT_KEY_HANDLE *phClientTrafficKey, _Out_ NCRYPT_KEY_HANDLE *phServerTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandWriteKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hBaseTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey, _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandExporterMasterKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue, _Out_ NCRYPT_KEY_HANDLE *phExporterMasterKey, _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandResumptionMasterKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue, _Out_ NCRYPT_KEY_HANDLE *phResumptionMasterKey, _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandBinderKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phBinderKey, _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandPreSharedKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hResumptionMasterKey,
    _In_reads_bytes_(cbTicketNonce) PBYTE pbTicketNonce, _In_ DWORD cbTicketNonce, _Out_ NCRYPT_KEY_HANDLE *phPreSharedKey,
    _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslExpandNextGenTrafficKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phNewTrafficKey, _In_opt_ PNCryptBufferDesc pParameterList, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslDuplicateTranscriptHash(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_HASH_HANDLE hTranscriptHash,
    _Out_ NCRYPT_HASH_HANDLE *phDuplicateHash);

SECURITY_STATUS WINAPI SslCombineKeys(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ USHORT wGroup, _In_ NCRYPT_KEY_HANDLE hFirstKey,
    _In_ NCRYPT_KEY_HANDLE hSecondKey, _Out_ NCRYPT_KEY_HANDLE *phCombinedKey, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslDeriveSessionTicketKey(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ DWORD dwKeyType,
    _In_reads_bytes_(cbKeyMaterial) PBYTE pbKeyMaterial, _In_ DWORD cbKeyMaterial, _In_reads_bytes_opt_(cbKeyName) PBYTE pbKeyName,
    _In_ DWORD cbKeyName, _Out_ NCRYPT_KEY_HANDLE *phTicketKey, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslGetSessionTicketProtectionHeaderSize(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ DWORD dwReserved,
    _Out_ DWORD *pcbHeader, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslProtectSessionTicket(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput, _In_ DWORD cbInput, _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput, _In_ DWORD dwFlags);

SECURITY_STATUS WINAPI SslUnprotectSessionTicket(_In_ NCRYPT_PROV_HANDLE hSslProvider, _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput, _In_ DWORD cbInput, _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput, _In_ DWORD dwFlags);

/* Provider function table, same order as the provider exposes it */

typedef SECURITY_STATUS (WINAPI *SslComputeClientAuthHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_HASH_HANDLE, LPCWSTR, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslComputeEapKeyBlockFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslComputeFinishedHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_HASH_HANDLE, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslCreateEphemeralKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE *, DWORD, DWORD, DWORD, DWORD, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslCreateHandshakeHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_HASH_HANDLE *, DWORD, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslDecryptPacketFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD, DWORD *, ULONGLONG, DWORD);
typedef SECURITY_STATUS (WINAPI *SslEncryptPacketFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD, DWORD *, ULONGLONG, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslEnumCipherSuitesFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_SSL_CIPHER_SUITE **, PVOID *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExportKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, LPCWSTR, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslFreeBufferFn)(PVOID);
typedef SECURITY_STATUS (WINAPI *SslFreeObjectFn)(NCRYPT_HANDLE, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGenerateMasterKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, DWORD, DWORD, PNCryptBufferDesc, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGenerateSessionKeysFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGetKeyPropertyFn)(NCRYPT_KEY_HANDLE, LPCWSTR, PBYTE *, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGetProviderPropertyFn)(NCRYPT_PROV_HANDLE, LPCWSTR, PBYTE *, DWORD *, PVOID *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslHashHandshakeFn)(NCRYPT_PROV_HANDLE, NCRYPT_HASH_HANDLE, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslImportMasterKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, DWORD, DWORD, PNCryptBufferDesc, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslImportKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE *, LPCWSTR, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslLookupCipherSuiteInfoFn)(NCRYPT_PROV_HANDLE, DWORD, DWORD, DWORD, NCRYPT_SSL_CIPHER_SUITE *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslOpenPrivateKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE *, PCCERT_CONTEXT, DWORD);
typedef SECURITY_STATUS (WINAPI *SslOpenProviderFn)(NCRYPT_PROV_HANDLE *, LPCWSTR, DWORD);
typedef SECURITY_STATUS (WINAPI *SslSignHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslVerifySignatureFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslLookupCipherLengthsFn)(NCRYPT_PROV_HANDLE, DWORD, DWORD, DWORD, NCRYPT_SSL_CIPHER_LENGTHS *, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslCreateClientAuthHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_HASH_HANDLE *, DWORD, DWORD, LPCWSTR, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGetCipherSuitePRFHashAlgorithmFn)(NCRYPT_PROV_HANDLE, DWORD, DWORD, DWORD, LPWSTR, DWORD);
typedef SECURITY_STATUS (WINAPI *SslComputeSessionHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_HASH_HANDLE, DWORD, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGeneratePreMasterKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, DWORD, DWORD, PNCryptBufferDesc, PBYTE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslEnumEccCurvesFn)(NCRYPT_PROV_HANDLE, DWORD *, NCRYPT_SSL_ECC_CURVE **, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExportKeyingMaterialFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PSTR, PBYTE, DWORD, PBYTE, WORD, PBYTE, DWORD, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExtractEarlyKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, DWORD, DWORD, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExtractHandshakeKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExtractMasterKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandTrafficKeysFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_HASH_HANDLE, NCRYPT_KEY_HANDLE *, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandWriteKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandExporterMasterKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_HASH_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslEnumCipherSuitesExFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PVOID *, PVOID *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandResumptionMasterKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_HASH_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslDuplicateTranscriptHashFn)(NCRYPT_PROV_HANDLE, NCRYPT_HASH_HANDLE, NCRYPT_HASH_HANDLE *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandBinderKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandPreSharedKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslExpandNextGenTrafficKeyFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, PNCryptBufferDesc, DWORD);
typedef SECURITY_STATUS (WINAPI *SslDeriveSessionTicketKeyFn)(NCRYPT_PROV_HANDLE, DWORD, PBYTE, DWORD, PBYTE, DWORD, NCRYPT_KEY_HANDLE *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslGetSessionTicketProtectionHeaderSizeFn)(NCRYPT_PROV_HANDLE, DWORD, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslProtectSessionTicketFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslUnprotectSessionTicketFn)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, PBYTE, DWORD, PBYTE, DWORD *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslCombineKeysFn)(NCRYPT_PROV_HANDLE, USHORT, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE *, DWORD);
typedef SECURITY_STATUS (WINAPI *SslEnumGroupsFn)(NCRYPT_PROV_HANDLE, DWORD *, PVOID *, DWORD);

typedef struct _NCRYPT_SSL_FUNCTION_TABLE
{
    BCRYPT_INTERFACE_VERSION Version;
    SslComputeClientAuthHashFn ComputeClientAuthHash;
    SslComputeEapKeyBlockFn ComputeEapKeyBlock;
    SslComputeFinishedHashFn ComputeFinishedHash;
    SslCreateEphemeralKeyFn CreateEphemeralKey;
    SslCreateHandshakeHashFn CreateHandshakeHash;
    SslDecryptPacketFn DecryptPacket;
    SslEncryptPacketFn EncryptPacket;
    SslEnumCipherSuitesFn EnumCipherSuites;
    SslExportKeyFn ExportKey;
    SslFreeBufferFn FreeBuffer;
    SslFreeObjectFn FreeObject;
    SslGenerateMasterKeyFn GenerateMasterKey;
    SslGenerateSessionKeysFn GenerateSessionKeys;
    SslGetKeyPropertyFn GetKeyProperty;
    SslGetProviderPropertyFn GetProviderProperty;
    SslHashHandshakeFn HashHandshake;
    SslImportMasterKeyFn ImportMasterKey;
    SslImportKeyFn ImportKey;
    SslLookupCipherSuiteInfoFn LookupCipherSuiteInfo;
    SslOpenPrivateKeyFn OpenPrivateKey;
    SslOpenProviderFn OpenProvider;
    SslSignHashFn SignHash;
    SslVerifySignatureFn VerifySignature;
    /* Version 2 */
    SslLookupCipherLengthsFn LookupCipherLengths;
    SslCreateClientAuthHashFn CreateClientAuthHash;
    SslGetCipherSuitePRFHashAlgorithmFn GetCipherSuitePRFHashAlgorithm;
    /* Version 3 */
    SslComputeSessionHashFn ComputeSessionHash;
    SslGeneratePreMasterKeyFn GeneratePreMasterKey;
    SslEnumEccCurvesFn EnumEccCurves;
    SslExportKeyingMaterialFn ExportKeyingMaterial;
    /* Version 4 */
    SslExtractEarlyKeyFn ExtractEarlyKey;
    SslExtractHandshakeKeyFn ExtractHandshakeKey;
    SslExtractMasterKeyFn ExtractMasterKey;
    SslExpandTrafficKeysFn ExpandTrafficKeys;
    SslExpandWriteKeyFn ExpandWriteKey;
    SslExpandExporterMasterKeyFn ExpandExporterMasterKey;
    SslEnumCipherSuitesExFn EnumCipherSuitesEx;
    /* Version 5 */
    SslExpandResumptionMasterKeyFn ExpandResumptionMasterKey;
    SslDuplicateTranscriptHashFn DuplicateTranscriptHash;
    SslExpandBinderKeyFn ExpandBinderKey;
    SslExpandPreSharedKeyFn ExpandPreSharedKey;
    /* Version 6 */
    SslExpandNextGenTrafficKeyFn ExpandNextGenTrafficKey;
    /* Version 7 */
    SslDeriveSessionTicketKeyFn DeriveSessionTicketKey;
    SslGetSessionTicketProtectionHeaderSizeFn GetSessionTicketProtectionHeaderSize;
    SslProtectSessionTicketFn ProtectSessionTicket;
    SslUnprotectSessionTicketFn UnprotectSessionTicket;
    /* Version 8 */
    SslCombineKeysFn CombineKeys;
    SslEnumGroupsFn EnumGroups;
} NCRYPT_SSL_FUNCTION_TABLE;

typedef NTSTATUS (WINAPI *GetSChannelInterfaceFn)(
    _In_ LPCWSTR pszProviderName,
    _Out_ NCRYPT_SSL_FUNCTION_TABLE **ppFunctionTable,
    _In_ ULONG dwFlags);

NTSTATUS
WINAPI
GetSChannelInterface(
    _In_ LPCWSTR pszProviderName,
    _Out_ NCRYPT_SSL_FUNCTION_TABLE **ppFunctionTable,
    _In_ ULONG dwFlags);

#ifdef __cplusplus
}
#endif

#endif /* _SSLPROVIDER_H_ */
