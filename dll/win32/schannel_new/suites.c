/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Cipher suite, hash and signature scheme tables
 */

#include "schanp.h"

/* Listed in the default Windows preference order */
static const SCHAN_SUITE SchanSuites[] =
{
    { 0x1302, SchanKxTls13,      SchanBulkAesGcm,   32, SchanHashNone, SchanHashSha384, CALG_AES_256, L"TLS_AES_256_GCM_SHA384", 0 },
    { 0x1301, SchanKxTls13,      SchanBulkAesGcm,   16, SchanHashNone, SchanHashSha256, CALG_AES_128, L"TLS_AES_128_GCM_SHA256", 0 },
    { 0x1303, SchanKxTls13,      SchanBulkChaCha20, 32, SchanHashNone, SchanHashSha256, 0,            L"TLS_CHACHA20_POLY1305_SHA256", SCHAN_SUITE_OFF_BY_DEFAULT },
    { 0xC02C, SchanKxEcdheEcdsa, SchanBulkAesGcm, 32, SchanHashNone,   SchanHashSha384, CALG_AES_256, L"TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384", 0 },
    { 0xC02B, SchanKxEcdheEcdsa, SchanBulkAesGcm, 16, SchanHashNone,   SchanHashSha256, CALG_AES_128, L"TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256", 0 },
    { 0xC030, SchanKxEcdheRsa,   SchanBulkAesGcm, 32, SchanHashNone,   SchanHashSha384, CALG_AES_256, L"TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384", 0 },
    { 0xC02F, SchanKxEcdheRsa,   SchanBulkAesGcm, 16, SchanHashNone,   SchanHashSha256, CALG_AES_128, L"TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", 0 },
    { 0xC024, SchanKxEcdheEcdsa, SchanBulkAesCbc, 32, SchanHashSha384, SchanHashSha384, CALG_AES_256, L"TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA384", 0 },
    { 0xC023, SchanKxEcdheEcdsa, SchanBulkAesCbc, 16, SchanHashSha256, SchanHashSha256, CALG_AES_128, L"TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256", 0 },
    { 0xC028, SchanKxEcdheRsa,   SchanBulkAesCbc, 32, SchanHashSha384, SchanHashSha384, CALG_AES_256, L"TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA384", 0 },
    { 0xC027, SchanKxEcdheRsa,   SchanBulkAesCbc, 16, SchanHashSha256, SchanHashSha256, CALG_AES_128, L"TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256", 0 },
    { 0xC00A, SchanKxEcdheEcdsa, SchanBulkAesCbc, 32, SchanHashSha1,   SchanHashSha256, CALG_AES_256, L"TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA", 0 },
    { 0xC009, SchanKxEcdheEcdsa, SchanBulkAesCbc, 16, SchanHashSha1,   SchanHashSha256, CALG_AES_128, L"TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA", 0 },
    { 0xC014, SchanKxEcdheRsa,   SchanBulkAesCbc, 32, SchanHashSha1,   SchanHashSha256, CALG_AES_256, L"TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA", 0 },
    { 0xC013, SchanKxEcdheRsa,   SchanBulkAesCbc, 16, SchanHashSha1,   SchanHashSha256, CALG_AES_128, L"TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA", 0 },
    { 0x009D, SchanKxRsa,        SchanBulkAesGcm, 32, SchanHashNone,   SchanHashSha384, CALG_AES_256, L"TLS_RSA_WITH_AES_256_GCM_SHA384", 0 },
    { 0x009C, SchanKxRsa,        SchanBulkAesGcm, 16, SchanHashNone,   SchanHashSha256, CALG_AES_128, L"TLS_RSA_WITH_AES_128_GCM_SHA256", 0 },
    { 0x003D, SchanKxRsa,        SchanBulkAesCbc, 32, SchanHashSha256, SchanHashSha256, CALG_AES_256, L"TLS_RSA_WITH_AES_256_CBC_SHA256", 0 },
    { 0x003C, SchanKxRsa,        SchanBulkAesCbc, 16, SchanHashSha256, SchanHashSha256, CALG_AES_128, L"TLS_RSA_WITH_AES_128_CBC_SHA256", 0 },
    { 0x0035, SchanKxRsa,        SchanBulkAesCbc, 32, SchanHashSha1,   SchanHashSha256, CALG_AES_256, L"TLS_RSA_WITH_AES_256_CBC_SHA", 0 },
    { 0x002F, SchanKxRsa,        SchanBulkAesCbc, 16, SchanHashSha1,   SchanHashSha256, CALG_AES_128, L"TLS_RSA_WITH_AES_128_CBC_SHA", 0 },
};

PCSCHAN_SUITE
SchanFindSuite(
    _In_ ULONG Id)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(SchanSuites); i++)
    {
        if (SchanSuites[i].Id == Id)
            return &SchanSuites[i];
    }
    return NULL;
}

ULONG
SchanSuiteCount(VOID)
{
    return ARRAYSIZE(SchanSuites);
}

PCSCHAN_SUITE
SchanSuiteAt(
    _In_ ULONG Index)
{
    return &SchanSuites[Index];
}

static
BOOLEAN
SchanAlgListed(
    _In_ PSCHAN_CRED Cred,
    _In_ ALG_ID Alg)
{
    ULONG i;

    for (i = 0; i < Cred->AlgCount; i++)
    {
        if (Cred->Algs[i] == Alg)
            return TRUE;
    }
    return FALSE;
}

BOOLEAN
SchanSuiteAllowed(
    _In_ PSCHAN_CRED Cred,
    _In_ PCSCHAN_SUITE Suite)
{
    ULONG Bits = Suite->KeyBytes * 8;

    if (Suite->Flags & SCHAN_SUITE_OFF_BY_DEFAULT)
        return FALSE;
    if (Cred->MinStrength && Bits < Cred->MinStrength)
        return FALSE;
    if (Cred->MaxStrength && Cred->MaxStrength != (DWORD)-1 && Bits > Cred->MaxStrength)
        return FALSE;

    if (Cred->AlgCount)
    {
        if (!SchanAlgListed(Cred, Suite->CipherAlg) && !SchanAlgListed(Cred, CALG_AES))
            return FALSE;
    }
    return TRUE;
}

BOOLEAN
SchanSuiteIsTls13(
    _In_ PCSCHAN_SUITE Suite)
{
    return Suite->Exchange == SchanKxTls13;
}

PCSYMCRYPT_HASH
SchanHashAlgorithm(
    _In_ SCHAN_HASH Hash)
{
    switch (Hash)
    {
        case SchanHashSha1:
            return SymCryptSha1Algorithm;
        case SchanHashSha384:
            return SymCryptSha384Algorithm;
        case SchanHashSha512:
            return SymCryptSha512Algorithm;
        default:
            return SymCryptSha256Algorithm;
    }
}

ULONG
SchanHashSize(
    _In_ SCHAN_HASH Hash)
{
    switch (Hash)
    {
        case SchanHashSha1:
            return 20;
        case SchanHashSha256:
            return 32;
        case SchanHashSha384:
            return 48;
        case SchanHashSha512:
            return 64;
        default:
            return 0;
    }
}

ALG_ID
SchanHashAlgId(
    _In_ SCHAN_HASH Hash)
{
    switch (Hash)
    {
        case SchanHashSha1:
            return CALG_SHA1;
        case SchanHashSha256:
            return CALG_SHA_256;
        case SchanHashSha384:
            return CALG_SHA_384;
        case SchanHashSha512:
            return CALG_SHA_512;
        default:
            return 0;
    }
}

PCWSTR
SchanHashName(
    _In_ SCHAN_HASH Hash)
{
    switch (Hash)
    {
        case SchanHashSha1:
            return L"SHA1";
        case SchanHashSha256:
            return L"SHA256";
        case SchanHashSha384:
            return L"SHA384";
        case SchanHashSha512:
            return L"SHA512";
        default:
            return L"";
    }
}

SCHAN_HASH
SchanSchemeHash(
    _In_ USHORT Scheme)
{
    switch (Scheme)
    {
        case TLS_SIG_RSA_SHA1:
        case TLS_SIG_ECDSA_SHA1:
            return SchanHashSha1;
        case TLS_SIG_RSA_SHA256:
        case TLS_SIG_ECDSA_SHA256:
        case TLS_SIG_PSS_SHA256:
            return SchanHashSha256;
        case TLS_SIG_RSA_SHA384:
        case TLS_SIG_ECDSA_SHA384:
        case TLS_SIG_PSS_SHA384:
            return SchanHashSha384;
        case TLS_SIG_RSA_SHA512:
        case TLS_SIG_ECDSA_SHA512:
        case TLS_SIG_PSS_SHA512:
            return SchanHashSha512;
        default:
            return SchanHashNone;
    }
}

SCHAN_KEYTYPE
SchanSchemeKeyType(
    _In_ USHORT Scheme)
{
    switch (Scheme & 0xFF)
    {
        case 0x01:
            return SchanKeyRsa;
        case 0x03:
            return SchanKeyEcdsa;
    }

    if (Scheme >= TLS_SIG_PSS_SHA256 && Scheme <= TLS_SIG_PSS_SHA512)
        return SchanKeyRsa;
    return SchanKeyNone;
}

BOOLEAN
SchanSchemeIsPss(
    _In_ USHORT Scheme)
{
    return Scheme >= TLS_SIG_PSS_SHA256 && Scheme <= TLS_SIG_PSS_SHA512;
}

ULONG
SchanGroupBits(
    _In_ USHORT Group)
{
    switch (Group)
    {
        case TLS_GROUP_P256:
            return 256;
        case TLS_GROUP_P384:
            return 384;
        case TLS_GROUP_P521:
            return 521;
        case TLS_GROUP_X25519:
            return 255;
        default:
            return 0;
    }
}
