/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Cipher suite, curve and property queries
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

#define NSP_ENUM_TAG 0x4550534E

typedef struct _NSP_ENUM
{
    ULONG Tag;
    ULONG Next;
    ULONG KeyAlgorithm;
} NSP_ENUM, *PNSP_ENUM;

static const struct
{
    PCWSTR Name;
    PCWSTR Oid;
    ULONG Bits;
    ULONG Type;
} NspCurveList[] =
{
    { L"curve25519", L"1.3.6.1.4.1.3029.1.5.1", 255, 29 },
    { L"nistP256", L"1.2.840.10045.3.1.7", 256, 23 },
    { L"nistP384", L"1.3.132.0.34", 384, 24 },
    { L"nistP521", L"1.3.132.0.35", 521, 25 },
};

/* Highest protocol a suite can run under, for enumeration */
static
ULONG
NspSuiteTopProtocol(
    _In_ PCNSP_SUITE Suite)
{
    if (Suite->Protocols & NSP_MASK_TLS1_3)
        return NSP_TLS1_3;
    if (Suite->Protocols & NSP_MASK_TLS1_2)
        return NSP_TLS1_2;
    if (Suite->Protocols & NSP_MASK_TLS1_1)
        return NSP_TLS1_1;
    if (Suite->Protocols & NSP_MASK_TLS1_0)
        return NSP_TLS1_0;
    return 0x0300;
}

static
VOID
NspFillSuite(
    _In_ PCNSP_SUITE Suite,
    _In_ ULONG Protocol,
    _Out_ NCRYPT_SSL_CIPHER_SUITE *Info)
{
    Info->dwProtocol = Protocol;
    Info->dwCipherSuite = Suite->Id;
    Info->dwBaseCipherSuite = Suite->Id;
    wcsncpy(Info->szCipherSuite, Suite->Name, NCRYPT_SSL_MAX_NAME_SIZE - 1);
    wcsncpy(Info->szCipher, Suite->Cipher, NCRYPT_SSL_MAX_NAME_SIZE - 1);
    Info->dwCipherLen = Suite->CipherBits;
    Info->dwCipherBlockLen = Suite->BlockSize;
    wcsncpy(Info->szHash, Suite->Hash, NCRYPT_SSL_MAX_NAME_SIZE - 1);
    Info->dwHashLen = 8 * Suite->HashBytes;
    wcsncpy(Info->szExchange, Suite->Exchange, NCRYPT_SSL_MAX_NAME_SIZE - 1);
    Info->dwMinExchangeLen = Suite->MinExchange;
    Info->dwMaxExchangeLen = Suite->MaxExchange;
    wcsncpy(Info->szCertificate, Suite->Certificate, NCRYPT_SSL_MAX_NAME_SIZE - 1);
}

SECURITY_STATUS
WINAPI
NspLookupCipherSuiteInfo(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_ NCRYPT_SSL_CIPHER_SUITE *pCipherSuite,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;

    UNREFERENCED_PARAMETER(dwKeyType);

    if (!NspProvider(hSslProvider) || !pCipherSuite)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite)
        return NTE_NOT_SUPPORTED;

    NspFillSuite(Suite, dwProtocol, pCipherSuite);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspLookupCipherLengths(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_writes_bytes_(cbCipherLengths) NCRYPT_SSL_CIPHER_LENGTHS *pCipherLengths,
    _In_ DWORD cbCipherLengths,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;

    UNREFERENCED_PARAMETER(dwKeyType);

    if (dwProtocol < NSP_TLS1_1)
        return NTE_NOT_SUPPORTED;
    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!pCipherLengths || cbCipherLengths < 20)
        return NTE_INVALID_HANDLE;
    if (dwFlags)
        return NTE_INVALID_HANDLE;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite)
        return NTE_NOT_SUPPORTED;

    pCipherLengths->cbLength = 20;
    pCipherLengths->dwHeaderLen = 0;
    pCipherLengths->dwFixedTrailerLen = 0;
    pCipherLengths->dwMaxFixedTrailerLen = 0;
    pCipherLengths->dwFlags = 0;

    if (Suite->Bulk == NspBulkAesGcm || Suite->Bulk == NspBulkChaCha)
    {
        pCipherLengths->dwFixedTrailerLen = NSP_AEAD_TAG;
        pCipherLengths->dwHeaderLen = (dwProtocol == NSP_TLS1_3) ? 0 : NSP_GCM_EXPLICIT;
        return ERROR_SUCCESS;
    }

    pCipherLengths->dwFixedTrailerLen = Suite->HashBytes;
    if (Suite->BlockSize > 1)
    {
        pCipherLengths->dwHeaderLen = Suite->BlockSize;
        pCipherLengths->dwMaxFixedTrailerLen = Suite->BlockSize;
        pCipherLengths->dwFlags = NCRYPT_SSL_CIPHER_LENGTHS_BLOCK_PADDING;
    }
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspGetCipherSuitePRFHashAlgorithm(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_writes_(NCRYPT_SSL_MAX_NAME_SIZE) LPWSTR szPRFHash,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;

    UNREFERENCED_PARAMETER(dwKeyType);

    if (dwProtocol < NSP_TLS1_2 || dwProtocol == 0xFEFF)
        return NTE_NOT_SUPPORTED;
    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite)
        return NTE_NOT_SUPPORTED;
    if (!szPRFHash)
        return NTE_INVALID_PARAMETER;

    wcsncpy(szPRFHash, NspSuitePrfName(Suite), NCRYPT_SSL_MAX_NAME_SIZE - 1);
    szPRFHash[NCRYPT_SSL_MAX_NAME_SIZE - 1] = 0;
    return ERROR_SUCCESS;
}

static
BOOLEAN
NspSuiteFitsKey(
    _In_ PCNSP_SUITE Suite,
    _In_ ULONG KeyAlgorithm)
{
    if (!KeyAlgorithm || !Suite->Certificate[0])
        return TRUE;
    if (KeyAlgorithm == 1)
        return !wcscmp(Suite->Certificate, L"RSA");
    if (KeyAlgorithm == 3)
        return !wcscmp(Suite->Certificate, L"ECDSA");
    return !wcscmp(Suite->Certificate, L"DSA");
}

SECURITY_STATUS
WINAPI
NspEnumCipherSuites(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ NCRYPT_SSL_CIPHER_SUITE **ppCipherSuite,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NULL;
    PNSP_ENUM State;
    PCNSP_SUITE Suite;
    NCRYPT_SSL_CIPHER_SUITE *Info;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (hPrivateKey)
    {
        Key = NspKey(hPrivateKey);
        if (!Key || Key->Kind != NspKeyPrivate)
            return NTE_INVALID_HANDLE;
    }
    if (!ppCipherSuite || !ppEnumState)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    State = *ppEnumState;
    if (!State)
    {
        State = NspAlloc(sizeof(*State));
        if (!State)
            return NTE_NO_MEMORY;
        State->Tag = NSP_ENUM_TAG;
        State->KeyAlgorithm = Key ? Key->Private.Algorithm : 0;
        *ppEnumState = State;
    }
    else if (State->Tag != NSP_ENUM_TAG)
    {
        return NTE_INVALID_PARAMETER;
    }

    for (;;)
    {
        Suite = NspSuiteAt(State->Next);
        if (!Suite)
            return NTE_NO_MORE_ITEMS;
        State->Next += 1;
        if (NspSuiteFitsKey(Suite, State->KeyAlgorithm))
            break;
    }

    Info = NspAlloc(sizeof(*Info));
    if (!Info)
        return NTE_NO_MEMORY;
    NspFillSuite(Suite, NspSuiteTopProtocol(Suite), Info);
    *ppCipherSuite = Info;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspEnumCipherSuitesEx(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ PVOID *ppCipherSuite,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(hPrivateKey);

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!ppCipherSuite || !ppEnumState)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NspEnumEccCurves(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ DWORD *pEccCurveCount,
    _Outptr_ NCRYPT_SSL_ECC_CURVE **ppEccCurve,
    _In_ DWORD dwFlags)
{
    NCRYPT_SSL_ECC_CURVE *Curves;
    ULONG i;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!pEccCurveCount || !ppEccCurve)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    Curves = NspAlloc(sizeof(*Curves) * ARRAYSIZE(NspCurveList));
    if (!Curves)
        return NTE_NO_MEMORY;

    for (i = 0; i < ARRAYSIZE(NspCurveList); i++)
    {
        wcsncpy(Curves[i].szCurveName, NspCurveList[i].Name, ARRAYSIZE(Curves[i].szCurveName) - 1);
        wcsncpy(Curves[i].szOID, NspCurveList[i].Oid, ARRAYSIZE(Curves[i].szOID) - 1);
        Curves[i].dwPublicKeyLength = NspCurveList[i].Bits;
        Curves[i].dwCurveType = NspCurveList[i].Type;
        Curves[i].dwFlags = 0;
    }

    *pEccCurveCount = ARRAYSIZE(NspCurveList);
    *ppEccCurve = Curves;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspEnumGroups(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ DWORD *pdwGroupCount,
    _Outptr_ PVOID *ppGroups,
    _In_ DWORD dwFlags)
{
    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!pdwGroupCount || !ppGroups)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    *pdwGroupCount = 0;
    *ppGroups = NULL;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NspGetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput,
    _Inout_opt_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(ppEnumState);

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!pszProperty || !ppbOutput || !pcbOutput)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NspGetKeyProperty(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspKey(hKey);
    PDWORD Value;

    if (!Key || (Key->Kind != NspKeyPrivate && Key->Kind != NspKeyEcc))
        return NTE_INVALID_HANDLE;
    if (!pszProperty || wcslen(pszProperty) > 64 || !ppbOutput || !pcbOutput)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    if (!wcscmp(pszProperty, L"KEYTYPE"))
    {
        if (Key->Kind != NspKeyEcc)
            return NTE_INVALID_PARAMETER;
        Value = NspAlloc(sizeof(*Value));
        if (!Value)
            return NTE_NO_MEMORY;
        *Value = (Key->Group == 29) ? 0 : Key->Group;
        *ppbOutput = (PBYTE)Value;
        *pcbOutput = sizeof(*Value);
        return ERROR_SUCCESS;
    }

    if (Key->Kind == NspKeyPrivate && Key->Private.Type == NspPrivateNcrypt)
    {
        DWORD Size = 0;
        PBYTE Buffer;
        SECURITY_STATUS Status;

        Status = NCryptGetProperty(Key->Private.Ncrypt, pszProperty, NULL, 0, &Size, 0);
        if (Status != ERROR_SUCCESS)
            return Status;
        Buffer = NspAlloc(Size ? Size : 1);
        if (!Buffer)
            return NTE_NO_MEMORY;
        Status = NCryptGetProperty(Key->Private.Ncrypt, pszProperty, Buffer, Size, &Size, 0);
        if (Status != ERROR_SUCCESS)
        {
            NspFree(Buffer);
            return Status;
        }
        *ppbOutput = Buffer;
        *pcbOutput = Size;
        return ERROR_SUCCESS;
    }

    return NTE_NOT_SUPPORTED;
}
