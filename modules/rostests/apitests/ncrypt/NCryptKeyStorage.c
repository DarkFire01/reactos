/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the Microsoft Software Key Storage Provider
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ncrypt.h>

#define TEST_KEY_NAME       L"ReactOS NCrypt apitest key"
#define TEST_LOCKED_NAME    L"ReactOS NCrypt apitest locked key"

static BYTE TestHash[32] =
{
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
    0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20
};

static BYTE TestMessage[] = "CNG key storage round trip";

/* Removes a key left over from an earlier run */
static
VOID
DeleteIfPresent(
    _In_ NCRYPT_PROV_HANDLE Provider,
    _In_ LPCWSTR Name)
{
    NCRYPT_KEY_HANDLE Key;

    if (NCryptOpenKey(Provider, &Key, Name, 0, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS)
    {
        if (NCryptDeleteKey(Key, NCRYPT_SILENT_FLAG) != ERROR_SUCCESS)
            NCryptFreeObject(Key);
    }
}

static
NCRYPT_KEY_HANDLE
CreateRsaKey(
    _In_ NCRYPT_PROV_HANDLE Provider,
    _In_opt_ LPCWSTR Name,
    _In_ DWORD ExportPolicy)
{
    NCRYPT_KEY_HANDLE Key = 0;
    SECURITY_STATUS Status;
    DWORD Length = 1024;

    Status = NCryptCreatePersistedKey(Provider, &Key, BCRYPT_RSA_ALGORITHM, Name, 0, NCRYPT_OVERWRITE_KEY_FLAG);
    ok(Status == ERROR_SUCCESS, "NCryptCreatePersistedKey returned 0x%lx\n", Status);
    if (Status != ERROR_SUCCESS)
        return 0;

    Status = NCryptSetProperty(Key, NCRYPT_LENGTH_PROPERTY, (PBYTE)&Length, sizeof(Length), 0);
    ok(Status == ERROR_SUCCESS, "Setting the length returned 0x%lx\n", Status);

    Status = NCryptSetProperty(Key, NCRYPT_EXPORT_POLICY_PROPERTY, (PBYTE)&ExportPolicy, sizeof(ExportPolicy), 0);
    ok(Status == ERROR_SUCCESS, "Setting the export policy returned 0x%lx\n", Status);

    Status = NCryptFinalizeKey(Key, 0);
    ok(Status == ERROR_SUCCESS, "NCryptFinalizeKey returned 0x%lx\n", Status);
    if (Status != ERROR_SUCCESS)
    {
        NCryptFreeObject(Key);
        return 0;
    }
    return Key;
}

static
VOID
TestSignVerify(
    _In_ NCRYPT_KEY_HANDLE Signer,
    _In_ NCRYPT_KEY_HANDLE Verifier)
{
    BCRYPT_PKCS1_PADDING_INFO Padding = { BCRYPT_SHA256_ALGORITHM };
    BYTE Signature[512];
    SECURITY_STATUS Status;
    DWORD Size = 0;

    Status = NCryptSignHash(Signer, &Padding, TestHash, sizeof(TestHash), NULL, 0, &Size, NCRYPT_PAD_PKCS1_FLAG);
    ok(Status == ERROR_SUCCESS, "Signature size query returned 0x%lx\n", Status);
    ok(Size == 128, "Signature size is %lu\n", Size);

    Status = NCryptSignHash(Signer, &Padding, TestHash, sizeof(TestHash), Signature, sizeof(Signature), &Size,
                            NCRYPT_PAD_PKCS1_FLAG);
    ok(Status == ERROR_SUCCESS, "NCryptSignHash returned 0x%lx\n", Status);
    if (Status != ERROR_SUCCESS)
        return;

    Status = NCryptVerifySignature(Verifier, &Padding, TestHash, sizeof(TestHash), Signature, Size,
                                   NCRYPT_PAD_PKCS1_FLAG);
    ok(Status == ERROR_SUCCESS, "NCryptVerifySignature returned 0x%lx\n", Status);

    Signature[0] ^= 0xFF;
    Status = NCryptVerifySignature(Verifier, &Padding, TestHash, sizeof(TestHash), Signature, Size,
                                   NCRYPT_PAD_PKCS1_FLAG);
    ok(Status == NTE_BAD_SIGNATURE, "Verifying a damaged signature returned 0x%lx\n", Status);
}

static
VOID
TestEncryptDecrypt(
    _In_ NCRYPT_KEY_HANDLE Encryptor,
    _In_ NCRYPT_KEY_HANDLE Decryptor)
{
    BYTE Cipher[512];
    BYTE Plain[512];
    SECURITY_STATUS Status;
    DWORD CipherSize = 0;
    DWORD PlainSize = 0;

    Status = NCryptEncrypt(Encryptor, TestMessage, sizeof(TestMessage), NULL, Cipher, sizeof(Cipher), &CipherSize,
                           NCRYPT_PAD_PKCS1_FLAG);
    ok(Status == ERROR_SUCCESS, "NCryptEncrypt returned 0x%lx\n", Status);
    ok(CipherSize == 128, "Cipher size is %lu\n", CipherSize);
    if (Status != ERROR_SUCCESS)
        return;

    Status = NCryptDecrypt(Decryptor, Cipher, CipherSize, NULL, Plain, sizeof(Plain), &PlainSize,
                           NCRYPT_PAD_PKCS1_FLAG);
    ok(Status == ERROR_SUCCESS, "NCryptDecrypt returned 0x%lx\n", Status);
    ok(PlainSize == sizeof(TestMessage), "Plain size is %lu\n", PlainSize);
    ok(!memcmp(Plain, TestMessage, sizeof(TestMessage)), "Decrypted data differs\n");
}

static
VOID
TestProvider(
    _In_ NCRYPT_PROV_HANDLE Provider)
{
    NCryptAlgorithmName *Algorithms = NULL;
    SECURITY_STATUS Status;
    WCHAR Name[64];
    DWORD Count = 0;
    DWORD Size = 0;
    DWORD Value;

    ok(NCryptIsAlgSupported(Provider, BCRYPT_RSA_ALGORITHM, 0) == ERROR_SUCCESS, "RSA is not supported\n");
    ok(NCryptIsAlgSupported(Provider, BCRYPT_ECDSA_P256_ALGORITHM, 0) == ERROR_SUCCESS, "ECDSA_P256 is not supported\n");
    ok(NCryptIsAlgSupported(Provider, L"NOT_AN_ALGORITHM", 0) == NTE_NOT_SUPPORTED, "Unknown algorithm accepted\n");

    Status = NCryptGetProperty(Provider, NCRYPT_NAME_PROPERTY, (PBYTE)Name, sizeof(Name), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Getting the provider name returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
        ok(!wcscmp(Name, MS_KEY_STORAGE_PROVIDER), "Provider name is %S\n", Name);

    Status = NCryptGetProperty(Provider, NCRYPT_IMPL_TYPE_PROPERTY, (PBYTE)&Value, sizeof(Value), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Getting the implementation type returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
        ok(Value & NCRYPT_IMPL_SOFTWARE_FLAG, "Implementation type is 0x%lx\n", Value);

    Status = NCryptEnumAlgorithms(Provider, NCRYPT_SIGNATURE_OPERATION, &Count, &Algorithms, 0);
    ok(Status == ERROR_SUCCESS, "NCryptEnumAlgorithms returned 0x%lx\n", Status);
    ok(Count >= 4, "Only %lu signature algorithms\n", Count);
    if (Algorithms)
        NCryptFreeBuffer(Algorithms);
}

static
VOID
TestEphemeralRsa(
    _In_ NCRYPT_PROV_HANDLE Provider)
{
    NCRYPT_KEY_HANDLE Key;
    NCRYPT_KEY_HANDLE Public = 0;
    SECURITY_STATUS Status;
    BYTE Blob[1024];
    DWORD Size = 0;

    Key = CreateRsaKey(Provider, NULL, 0);
    if (!Key)
        return;

    Status = NCryptExportKey(Key, 0, BCRYPT_RSAPUBLIC_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Exporting the public key returned 0x%lx\n", Status);

    Status = NCryptExportKey(Key, 0, BCRYPT_RSAPRIVATE_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
    ok(Status == NTE_NOT_SUPPORTED, "Exporting a locked private key returned 0x%lx\n", Status);

    /* schannel imports a server key from a CAPI public blob and encrypts with PKCS1 */
    Status = NCryptExportKey(Key, 0, LEGACY_RSAPUBLIC_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Exporting a CAPI public blob returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
    {
        Status = NCryptImportKey(Provider, 0, LEGACY_RSAPUBLIC_BLOB, NULL, &Public, Blob, Size, 0);
        ok(Status == ERROR_SUCCESS, "Importing a CAPI public blob returned 0x%lx\n", Status);
    }

    TestSignVerify(Key, Public ? Public : Key);
    TestEncryptDecrypt(Public ? Public : Key, Key);

    if (Public)
    {
        Status = NCryptDecrypt(Public, Blob, 128, NULL, Blob, sizeof(Blob), &Size, NCRYPT_PAD_PKCS1_FLAG);
        ok(Status != ERROR_SUCCESS, "Decrypting with a public key succeeded\n");
        NCryptFreeObject(Public);
    }

    NCryptFreeObject(Key);
}

static
VOID
TestPersistedRsa(
    _In_ NCRYPT_PROV_HANDLE Provider)
{
    NCRYPT_KEY_HANDLE Created;
    NCRYPT_KEY_HANDLE Opened = 0;
    NCRYPT_KEY_HANDLE Again = 0;
    SECURITY_STATUS Status;
    WCHAR Algorithm[32];
    BYTE Blob[2048];
    DWORD Size = 0;
    DWORD Value = 0;

    DeleteIfPresent(Provider, TEST_KEY_NAME);

    Status = NCryptOpenKey(Provider, &Opened, TEST_KEY_NAME, 0, 0);
    ok(Status == NTE_BAD_KEYSET, "Opening a missing key returned 0x%lx\n", Status);

    Created = CreateRsaKey(Provider, TEST_KEY_NAME, NCRYPT_ALLOW_EXPORT_FLAG | NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG);
    if (!Created)
        return;

    /* Same name without the overwrite flag */
    Status = NCryptCreatePersistedKey(Provider, &Again, BCRYPT_RSA_ALGORITHM, TEST_KEY_NAME, 0, 0);
    ok(Status == ERROR_SUCCESS, "NCryptCreatePersistedKey returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
    {
        Status = NCryptFinalizeKey(Again, 0);
        ok(Status == NTE_EXISTS, "Finalizing over an existing key returned 0x%lx\n", Status);
        NCryptFreeObject(Again);
    }

    Status = NCryptOpenKey(Provider, &Opened, TEST_KEY_NAME, 0, 0);
    ok(Status == ERROR_SUCCESS, "Reopening the key returned 0x%lx\n", Status);
    if (Status != ERROR_SUCCESS)
    {
        NCryptDeleteKey(Created, 0);
        return;
    }

    Status = NCryptGetProperty(Opened, NCRYPT_ALGORITHM_PROPERTY, (PBYTE)Algorithm, sizeof(Algorithm), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Getting the algorithm returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
        ok(!wcscmp(Algorithm, BCRYPT_RSA_ALGORITHM), "Algorithm is %S\n", Algorithm);

    Status = NCryptGetProperty(Opened, NCRYPT_LENGTH_PROPERTY, (PBYTE)&Value, sizeof(Value), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Getting the length returned 0x%lx\n", Status);
    ok(Value == 1024, "Length is %lu\n", Value);

    Status = NCryptGetProperty(Opened, NCRYPT_EXPORT_POLICY_PROPERTY, (PBYTE)&Value, sizeof(Value), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Getting the export policy returned 0x%lx\n", Status);
    ok(Value == (NCRYPT_ALLOW_EXPORT_FLAG | NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG), "Export policy is 0x%lx\n", Value);

    /* The stored private key is the one that was created */
    TestSignVerify(Opened, Created);
    TestEncryptDecrypt(Created, Opened);

    Status = NCryptExportKey(Opened, 0, BCRYPT_RSAFULLPRIVATE_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Exporting an exportable private key returned 0x%lx\n", Status);

    Status = NCryptExportKey(Opened, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
    ok(Status == ERROR_SUCCESS, "Exporting PKCS8 returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
        ok(Blob[0] == 0x30, "PKCS8 does not start with a sequence\n");

    Value = 0;
    Status = NCryptSetProperty(Opened, NCRYPT_EXPORT_POLICY_PROPERTY, (PBYTE)&Value, sizeof(Value), 0);
    ok(Status == NTE_BAD_KEY_STATE, "Changing the policy of a finalized key returned 0x%lx\n", Status);

    NCryptFreeObject(Opened);

    Status = NCryptDeleteKey(Created, 0);
    ok(Status == ERROR_SUCCESS, "NCryptDeleteKey returned 0x%lx\n", Status);

    Status = NCryptOpenKey(Provider, &Opened, TEST_KEY_NAME, 0, 0);
    ok(Status == NTE_BAD_KEYSET, "Opening a deleted key returned 0x%lx\n", Status);
}

static
VOID
TestExportPolicy(
    _In_ NCRYPT_PROV_HANDLE Provider)
{
    NCRYPT_KEY_HANDLE Created;
    NCRYPT_KEY_HANDLE Opened;
    SECURITY_STATUS Status;
    BYTE Blob[2048];
    DWORD Size = 0;

    DeleteIfPresent(Provider, TEST_LOCKED_NAME);

    Created = CreateRsaKey(Provider, TEST_LOCKED_NAME, 0);
    if (!Created)
        return;

    Status = NCryptOpenKey(Provider, &Opened, TEST_LOCKED_NAME, 0, 0);
    ok(Status == ERROR_SUCCESS, "Reopening the key returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
    {
        Status = NCryptExportKey(Opened, 0, BCRYPT_RSAPRIVATE_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
        ok(Status == NTE_NOT_SUPPORTED, "Exporting a locked private key returned 0x%lx\n", Status);

        Status = NCryptExportKey(Opened, 0, NCRYPT_PKCS8_PRIVATE_KEY_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
        ok(Status == NTE_NOT_SUPPORTED, "Exporting locked PKCS8 returned 0x%lx\n", Status);

        Status = NCryptExportKey(Opened, 0, BCRYPT_RSAPUBLIC_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
        ok(Status == ERROR_SUCCESS, "Exporting the public key returned 0x%lx\n", Status);

        Status = NCryptExportKey(Opened, 0, BCRYPT_ECCPUBLIC_BLOB, NULL, Blob, sizeof(Blob), &Size, 0);
        ok(Status == NTE_BAD_TYPE, "Exporting a blob of another algorithm returned 0x%lx\n", Status);

        NCryptFreeObject(Opened);
    }

    Status = NCryptDeleteKey(Created, 0);
    ok(Status == ERROR_SUCCESS, "NCryptDeleteKey returned 0x%lx\n", Status);
}

static
VOID
TestEcc(
    _In_ NCRYPT_PROV_HANDLE Provider)
{
    NCRYPT_KEY_HANDLE Signer = 0;
    NCRYPT_KEY_HANDLE First = 0;
    NCRYPT_KEY_HANDLE Second = 0;
    NCRYPT_SECRET_HANDLE FirstSecret = 0;
    NCRYPT_SECRET_HANDLE SecondSecret = 0;
    BYTE FirstKey[64];
    BYTE SecondKey[64];
    BYTE Signature[128];
    SECURITY_STATUS Status;
    DWORD FirstSize = 0;
    DWORD SecondSize = 0;
    DWORD Size = 0;

    Status = NCryptCreatePersistedKey(Provider, &Signer, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0, 0);
    ok(Status == ERROR_SUCCESS, "Creating an ECDSA key returned 0x%lx\n", Status);
    if (Status == ERROR_SUCCESS)
    {
        Status = NCryptFinalizeKey(Signer, 0);
        ok(Status == ERROR_SUCCESS, "Finalizing an ECDSA key returned 0x%lx\n", Status);

        Status = NCryptSignHash(Signer, NULL, TestHash, sizeof(TestHash), Signature, sizeof(Signature), &Size, 0);
        ok(Status == ERROR_SUCCESS, "ECDSA signing returned 0x%lx\n", Status);
        ok(Size == 64, "ECDSA signature size is %lu\n", Size);

        Status = NCryptVerifySignature(Signer, NULL, TestHash, sizeof(TestHash), Signature, Size, 0);
        ok(Status == ERROR_SUCCESS, "ECDSA verification returned 0x%lx\n", Status);

        NCryptFreeObject(Signer);
    }

    if (NCryptCreatePersistedKey(Provider, &First, BCRYPT_ECDH_P256_ALGORITHM, NULL, 0, 0) != ERROR_SUCCESS ||
        NCryptFinalizeKey(First, 0) != ERROR_SUCCESS ||
        NCryptCreatePersistedKey(Provider, &Second, BCRYPT_ECDH_P256_ALGORITHM, NULL, 0, 0) != ERROR_SUCCESS ||
        NCryptFinalizeKey(Second, 0) != ERROR_SUCCESS)
    {
        ok(0, "Creating the ECDH keys failed\n");
        goto Cleanup;
    }

    Status = NCryptSecretAgreement(First, Second, &FirstSecret, 0);
    ok(Status == ERROR_SUCCESS, "First secret agreement returned 0x%lx\n", Status);
    Status = NCryptSecretAgreement(Second, First, &SecondSecret, 0);
    ok(Status == ERROR_SUCCESS, "Second secret agreement returned 0x%lx\n", Status);
    if (!FirstSecret || !SecondSecret)
        goto Cleanup;

    Status = NCryptDeriveKey(FirstSecret, BCRYPT_KDF_HASH, NULL, FirstKey, sizeof(FirstKey), &FirstSize, 0);
    ok(Status == ERROR_SUCCESS, "First derivation returned 0x%lx\n", Status);
    Status = NCryptDeriveKey(SecondSecret, BCRYPT_KDF_HASH, NULL, SecondKey, sizeof(SecondKey), &SecondSize, 0);
    ok(Status == ERROR_SUCCESS, "Second derivation returned 0x%lx\n", Status);
    ok(FirstSize == SecondSize && !memcmp(FirstKey, SecondKey, FirstSize), "Agreed secrets differ\n");

Cleanup:
    if (FirstSecret)
        NCryptFreeObject(FirstSecret);
    if (SecondSecret)
        NCryptFreeObject(SecondSecret);
    if (First)
        NCryptFreeObject(First);
    if (Second)
        NCryptFreeObject(Second);
}

START_TEST(NCryptKeyStorage)
{
    NCRYPT_PROV_HANDLE Provider;
    SECURITY_STATUS Status;

    Status = NCryptOpenStorageProvider(&Provider, MS_KEY_STORAGE_PROVIDER, 0);
    ok(Status == ERROR_SUCCESS, "NCryptOpenStorageProvider returned 0x%lx\n", Status);
    if (Status != ERROR_SUCCESS)
    {
        skip("The software key storage provider is not available\n");
        return;
    }

    TestProvider(Provider);
    TestEphemeralRsa(Provider);
    TestPersistedRsa(Provider);
    TestExportPolicy(Provider);
    TestEcc(Provider);

    NCryptFreeObject(Provider);
}
