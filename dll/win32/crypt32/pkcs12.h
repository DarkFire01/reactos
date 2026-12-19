/*
 * PROJECT:     ReactOS crypt32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     PKCS #12 (PFX) blob parser definitions
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#ifndef _CRYPT32_PKCS12_H_
#define _CRYPT32_PKCS12_H_

/* Pkcs12Parse flags */
#define PFX_PARSE_SKIP_KEYS        0x00000001
#define PFX_PARSE_PLAIN_ONLY       0x00000002

/** Attributes found on one safe bag. */
typedef struct _PFX_BAG_ATTRIBUTES
{
    PWSTR FriendlyName;
    PWSTR ProviderName;
    CRYPT_DATA_BLOB LocalKeyId;
    BOOL MachineKeySet;
} PFX_BAG_ATTRIBUTES, *PPFX_BAG_ATTRIBUTES;

/** One certificate bag. */
typedef struct _PFX_CERT_ENTRY
{
    CRYPT_DATA_BLOB Encoded;
    PFX_BAG_ATTRIBUTES Attributes;
} PFX_CERT_ENTRY, *PPFX_CERT_ENTRY;

/** One private key bag, already decrypted to a PrivateKeyInfo. */
typedef struct _PFX_KEY_ENTRY
{
    CRYPT_DATA_BLOB PrivateKeyInfo;
    PFX_BAG_ATTRIBUTES Attributes;
} PFX_KEY_ENTRY, *PPFX_KEY_ENTRY;

/** Everything a PFX blob carries that the importer uses. */
typedef struct _PFX_CONTENTS
{
    ULONG CertCount;
    PPFX_CERT_ENTRY Certs;
    ULONG KeyCount;
    PPFX_KEY_ENTRY Keys;
} PFX_CONTENTS, *PPFX_CONTENTS;

DWORD
Pkcs12Parse(
    _In_ const CRYPT_DATA_BLOB *Pfx,
    _In_reads_bytes_opt_(PasswordBytes) PCWSTR Password,
    _In_ DWORD PasswordBytes,
    _In_ DWORD Flags,
    _Out_ PPFX_CONTENTS Contents);

VOID
Pkcs12FreeContents(
    _Inout_ PPFX_CONTENTS Contents);

BOOL
Pkcs12LooksLikePfx(
    _In_ const CRYPT_DATA_BLOB *Pfx);

BOOL
Pkcs12ReadPrivateKeyInfo(
    _In_ const CRYPT_DATA_BLOB *PrivateKeyInfo,
    _Out_writes_z_(OidSize) PSTR Oid,
    _In_ SIZE_T OidSize,
    _Out_ PCRYPT_DATA_BLOB PrivateKey);

#endif /* _CRYPT32_PKCS12_H_ */
