/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Cipher suite table and algorithm lookups
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

#define P_LEGACY    (NSP_MASK_TLS1_0 | NSP_MASK_TLS1_1 | NSP_MASK_TLS1_2 | NSP_MASK_DTLS1_0 | NSP_MASK_DTLS1_2)
#define P_TLS12     (NSP_MASK_TLS1_2 | NSP_MASK_DTLS1_2)
#define P_TLS13     NSP_MASK_TLS1_3
#define P_STREAM    (NSP_MASK_SSL3 | NSP_MASK_TLS1_0 | NSP_MASK_TLS1_1 | NSP_MASK_TLS1_2)
#define P_EXPORT    (NSP_MASK_SSL3 | NSP_MASK_TLS1_0)
#define P_RSA3DES   (NSP_MASK_SSL3 | P_LEGACY)

#define AES(b)      L"AES", CALG_AES, b, (b) / 8, 16, NspBulkAesCbc
#define AESG(b)     L"AES", CALG_AES, b, (b) / 8, 16, NspBulkAesGcm
#define DES3        L"3DES", CALG_3DES, 168, 24, 8, NspBulk3DesCbc
#define DES1        L"DES", CALG_DES, 56, 8, 8, NspBulkDesCbc
#define RC4(b, k)   L"RC4", CALG_RC4, b, k, 1, NspBulkRc4
#define NOCIPHER    L"", 0, 0, 0, 1, NspBulkNull

#define MSHA1       L"SHA1", CALG_SHA1, 20, NspHashSha1
#define MSHA256     L"SHA256", CALG_SHA_256, 32, NspHashSha256
#define MSHA384     L"SHA384", CALG_SHA_384, 48, NspHashSha384
#define MMD5        L"MD5", CALG_MD5, 16, NspHashMd5
#define MAEAD       L"", 0, 0, NspHashNone

#define XRSA        L"RSA", NSP_EXCH_RSA, 512, 16384, NspKxRsa
#define XRSA1024    L"RSA", NSP_EXCH_RSA, 512, 1024, NspKxRsa
#define XRSA512     L"RSA", NSP_EXCH_RSA, 512, 512, NspKxRsa
#define XDH         L"DH", NSP_EXCH_DH, 1024, 1024, NspKxDh
#define XECDH       L"ECDH", NSP_EXCH_ECDH, 0, 65536, NspKxEcdh
#define XPSK        L"PSK", 0, 0, 256, NspKxPsk
#define XNONE       L"", 0, 0, 0, NspKxNone

/* Same suites and order as the Windows 11 provider */
static const NSP_SUITE NspSuites[] =
{
    { P_LEGACY, 0x002F, L"TLS_RSA_WITH_AES_128_CBC_SHA", AES(128), MSHA1, XRSA, L"RSA", FALSE, NspHashNone },
    { P_LEGACY, 0x0035, L"TLS_RSA_WITH_AES_256_CBC_SHA", AES(256), MSHA1, XRSA, L"RSA", FALSE, NspHashNone },
    { P_STREAM, 0x0004, L"TLS_RSA_WITH_RC4_128_MD5", RC4(128, 16), MMD5, XRSA, L"RSA", FALSE, NspHashNone },
    { P_STREAM, 0x0005, L"TLS_RSA_WITH_RC4_128_SHA", RC4(128, 16), MSHA1, XRSA, L"RSA", FALSE, NspHashNone },
    { P_RSA3DES, 0x000A, L"TLS_RSA_WITH_3DES_EDE_CBC_SHA", DES3, MSHA1, XRSA, L"RSA", FALSE, NspHashNone },
    { P_LEGACY, 0x0032, L"TLS_DHE_DSS_WITH_AES_128_CBC_SHA", AES(128), MSHA1, XDH, L"DSA", FALSE, NspHashNone },
    { P_LEGACY, 0x0038, L"TLS_DHE_DSS_WITH_AES_256_CBC_SHA", AES(256), MSHA1, XDH, L"DSA", FALSE, NspHashNone },
    { P_RSA3DES, 0x0013, L"TLS_DHE_DSS_WITH_3DES_EDE_CBC_SHA", DES3, MSHA1, XDH, L"DSA", FALSE, NspHashNone },
    { P_LEGACY, 0x0039, L"TLS_DHE_RSA_WITH_AES_256_CBC_SHA", AES(256), MSHA1, XDH, L"RSA", FALSE, NspHashNone },
    { P_LEGACY, 0x0033, L"TLS_DHE_RSA_WITH_AES_128_CBC_SHA", AES(128), MSHA1, XDH, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x0040, L"TLS_DHE_DSS_WITH_AES_128_CBC_SHA256", AES(128), MSHA256, XDH, L"DSA", FALSE, NspHashNone },
    { P_TLS12, 0x006A, L"TLS_DHE_DSS_WITH_AES_256_CBC_SHA256", AES(256), MSHA256, XDH, L"DSA", FALSE, NspHashNone },
    { P_TLS12, 0x009E, L"TLS_DHE_RSA_WITH_AES_128_GCM_SHA256", AESG(128), MAEAD, XDH, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x009F, L"TLS_DHE_RSA_WITH_AES_256_GCM_SHA384", AESG(256), MAEAD, XDH, L"RSA", FALSE, NspHashSha384 },
    { P_EXPORT, 0x0009, L"TLS_RSA_WITH_DES_CBC_SHA", DES1, MSHA1, XRSA, L"RSA", FALSE, NspHashNone },
    { P_EXPORT, 0x0012, L"TLS_DHE_DSS_WITH_DES_CBC_SHA", DES1, MSHA1, XDH, L"DSA", FALSE, NspHashNone },
    { P_EXPORT, 0x0064, L"TLS_RSA_EXPORT1024_WITH_RC4_56_SHA", RC4(56, 7), MSHA1, XRSA1024, L"RSA", TRUE, NspHashNone },
    { P_EXPORT, 0x0062, L"TLS_RSA_EXPORT1024_WITH_DES_CBC_SHA", DES1, MSHA1, XRSA1024, L"RSA", TRUE, NspHashNone },
    { P_EXPORT, 0x0063, L"TLS_DHE_DSS_EXPORT1024_WITH_DES_CBC_SHA", DES1, MSHA1, XDH, L"DSA", TRUE, NspHashNone },
    { P_EXPORT, 0x0003, L"TLS_RSA_EXPORT_WITH_RC4_40_MD5", RC4(40, 5), MMD5, XRSA512, L"RSA", TRUE, NspHashNone },
    { P_RSA3DES, 0x0001, L"TLS_RSA_WITH_NULL_MD5", NOCIPHER, MMD5, XRSA, L"RSA", FALSE, NspHashNone },
    { P_RSA3DES, 0x0002, L"TLS_RSA_WITH_NULL_SHA", NOCIPHER, MSHA1, XRSA, L"RSA", FALSE, NspHashNone },
    { P_LEGACY, 0xC009, L"TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA", AES(128), MSHA1, XECDH, L"ECDSA", FALSE, NspHashNone },
    { P_LEGACY, 0xC00A, L"TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA", AES(256), MSHA1, XECDH, L"ECDSA", FALSE, NspHashNone },
    { P_LEGACY, 0xC013, L"TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA", AES(128), MSHA1, XECDH, L"RSA", FALSE, NspHashNone },
    { P_LEGACY, 0xC014, L"TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA", AES(256), MSHA1, XECDH, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x003B, L"TLS_RSA_WITH_NULL_SHA256", NOCIPHER, MSHA256, XRSA, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x003C, L"TLS_RSA_WITH_AES_128_CBC_SHA256", AES(128), MSHA256, XRSA, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x003D, L"TLS_RSA_WITH_AES_256_CBC_SHA256", AES(256), MSHA256, XRSA, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x009C, L"TLS_RSA_WITH_AES_128_GCM_SHA256", AESG(128), MAEAD, XRSA, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0x009D, L"TLS_RSA_WITH_AES_256_GCM_SHA384", AESG(256), MAEAD, XRSA, L"RSA", FALSE, NspHashSha384 },
    { P_TLS12, 0xC023, L"TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256", AES(128), MSHA256, XECDH, L"ECDSA", FALSE, NspHashNone },
    { P_TLS12, 0xC024, L"TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA384", AES(256), MSHA384, XECDH, L"ECDSA", FALSE, NspHashSha384 },
    { P_TLS12, 0xC02B, L"TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256", AESG(128), MAEAD, XECDH, L"ECDSA", FALSE, NspHashNone },
    { P_TLS12, 0xC02C, L"TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384", AESG(256), MAEAD, XECDH, L"ECDSA", FALSE, NspHashSha384 },
    { P_TLS12, 0xC027, L"TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256", AES(128), MSHA256, XECDH, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0xC028, L"TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA384", AES(256), MSHA384, XECDH, L"RSA", FALSE, NspHashSha384 },
    { P_TLS12, 0xC02F, L"TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", AESG(128), MAEAD, XECDH, L"RSA", FALSE, NspHashNone },
    { P_TLS12, 0xC030, L"TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384", AESG(256), MAEAD, XECDH, L"RSA", FALSE, NspHashSha384 },
    { P_TLS13, 0x1301, L"TLS_AES_128_GCM_SHA256", AESG(128), MAEAD, XNONE, L"", FALSE, NspHashNone },
    { P_TLS13, 0x1302, L"TLS_AES_256_GCM_SHA384", AESG(256), MAEAD, XNONE, L"", FALSE, NspHashSha384 },
    { P_TLS13, 0x1303, L"TLS_CHACHA20_POLY1305_SHA256", L"CHACHA20_POLY1305", 0, 256, 32, 1, NspBulkChaCha, MAEAD, XNONE, L"", FALSE, NspHashNone },
    { P_TLS12, 0x00A9, L"TLS_PSK_WITH_AES_256_GCM_SHA384", AESG(256), MAEAD, XPSK, L"", FALSE, NspHashSha384 },
    { P_TLS12, 0x00A8, L"TLS_PSK_WITH_AES_128_GCM_SHA256", AESG(128), MAEAD, XPSK, L"", FALSE, NspHashNone },
    { P_TLS12, 0x00AF, L"TLS_PSK_WITH_AES_256_CBC_SHA384", AES(256), MSHA384, XPSK, L"", FALSE, NspHashSha384 },
    { P_TLS12, 0x00AE, L"TLS_PSK_WITH_AES_128_CBC_SHA256", AES(128), MSHA256, XPSK, L"", FALSE, NspHashNone },
    { P_TLS12, 0x00B1, L"TLS_PSK_WITH_NULL_SHA384", NOCIPHER, MSHA384, XPSK, L"", FALSE, NspHashSha384 },
    { P_TLS12, 0x00B0, L"TLS_PSK_WITH_NULL_SHA256", NOCIPHER, MSHA256, XPSK, L"", FALSE, NspHashNone },
};

static const struct
{
    USHORT Protocol;
    ULONG Mask;
} NspProtocols[] =
{
    { NSP_TLS1_0, NSP_MASK_TLS1_0 },
    { NSP_TLS1_1, NSP_MASK_TLS1_1 },
    { NSP_TLS1_2, NSP_MASK_TLS1_2 },
    { NSP_TLS1_3, NSP_MASK_TLS1_3 },
    { 0x0300, NSP_MASK_SSL3 },
    { 0xFEFF, NSP_MASK_DTLS1_0 },
    { 0xFEFD, NSP_MASK_DTLS1_2 },
};

ULONG
NspProtocolMask(
    _In_ ULONG Protocol)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(NspProtocols); i++)
    {
        if (NspProtocols[i].Protocol == Protocol)
            return NspProtocols[i].Mask;
    }
    return 0;
}

PCNSP_SUITE
NspFindSuite(
    _In_ ULONG Protocol,
    _In_ ULONG Id)
{
    ULONG Mask = NspProtocolMask(Protocol);
    ULONG i;

    if (!Mask)
        return NULL;

    for (i = 0; i < ARRAYSIZE(NspSuites); i++)
    {
        if (NspSuites[i].Id == Id && (NspSuites[i].Protocols & Mask))
            return &NspSuites[i];
    }
    return NULL;
}

ULONG
NspSuiteCount(VOID)
{
    return ARRAYSIZE(NspSuites);
}

PCNSP_SUITE
NspSuiteAt(
    _In_ ULONG Index)
{
    return Index < ARRAYSIZE(NspSuites) ? &NspSuites[Index] : NULL;
}

/* Hash behind the PRF or HKDF for a suite; older protocols use MD5 and SHA-1 */
NSP_HASH_ID
NspSuitePrf(
    _In_ PCNSP_SUITE Suite,
    _In_ ULONG Protocol)
{
    if (Protocol < NSP_TLS1_2 || Protocol == 0xFEFF)
        return NspHashMd5Sha1;
    if (Suite && Suite->PrfHash != NspHashNone)
        return Suite->PrfHash;
    return NspHashSha256;
}

PCWSTR
NspSuitePrfName(
    _In_ PCNSP_SUITE Suite)
{
    return Suite->PrfHash == NspHashSha384 ? BCRYPT_SHA384_ALGORITHM : BCRYPT_SHA256_ALGORITHM;
}

PCSYMCRYPT_HASH
NspHashAlgorithm(
    _In_ NSP_HASH_ID Id)
{
    switch (Id)
    {
        case NspHashMd5:
            return SymCryptMd5Algorithm;
        case NspHashSha1:
            return SymCryptSha1Algorithm;
        case NspHashSha384:
            return SymCryptSha384Algorithm;
        case NspHashSha512:
            return SymCryptSha512Algorithm;
        default:
            return SymCryptSha256Algorithm;
    }
}

PCSYMCRYPT_MAC
NspMacAlgorithm(
    _In_ NSP_HASH_ID Id)
{
    switch (Id)
    {
        case NspHashMd5:
            return SymCryptHmacMd5Algorithm;
        case NspHashSha1:
            return SymCryptHmacSha1Algorithm;
        case NspHashSha384:
            return SymCryptHmacSha384Algorithm;
        case NspHashSha512:
            return SymCryptHmacSha512Algorithm;
        default:
            return SymCryptHmacSha256Algorithm;
    }
}

ULONG
NspHashSize(
    _In_ NSP_HASH_ID Id)
{
    switch (Id)
    {
        case NspHashMd5:
            return 16;
        case NspHashSha1:
            return 20;
        case NspHashSha256:
            return 32;
        case NspHashSha384:
            return 48;
        case NspHashSha512:
            return 64;
        case NspHashMd5Sha1:
            return 36;
        default:
            return 0;
    }
}

NSP_HASH_ID
NspHashFromName(
    _In_opt_ PCWSTR Name)
{
    if (!Name)
        return NspHashNone;
    if (!_wcsicmp(Name, BCRYPT_MD5_ALGORITHM))
        return NspHashMd5;
    if (!_wcsicmp(Name, BCRYPT_SHA1_ALGORITHM))
        return NspHashSha1;
    if (!_wcsicmp(Name, BCRYPT_SHA256_ALGORITHM))
        return NspHashSha256;
    if (!_wcsicmp(Name, BCRYPT_SHA384_ALGORITHM))
        return NspHashSha384;
    if (!_wcsicmp(Name, BCRYPT_SHA512_ALGORITHM))
        return NspHashSha512;
    return NspHashNone;
}
