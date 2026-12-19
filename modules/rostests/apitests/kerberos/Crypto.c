/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kerberos cryptosystem test vectors from RFC 3961, 3962 and 8009
 */

#ifndef KRB_HOST_TEST
#include <apitest.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <ntsecapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include "../../../../dll/win32/kerberos/krbcrypt.h"
#endif

static
ULONG
ParseHex(
    _In_ PCSTR Text,
    _Out_writes_bytes_(Max) PUCHAR Out,
    _In_ ULONG Max)
{
    ULONG Count = 0;

    while (*Text != 0 && Count < Max)
    {
        unsigned int Value;

        if (*Text == ' ')
        {
            Text++;
            continue;
        }

        if (sscanf(Text, "%2x", &Value) != 1)
            break;
        Out[Count++] = (UCHAR)Value;
        Text += 2;
    }

    return Count;
}


static
VOID
CheckHex(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ PCSTR Expected,
    _In_ PCSTR What)
{
    UCHAR Buffer[256];
    ULONG Count = ParseHex(Expected, Buffer, sizeof(Buffer));

    ok(Count == Length, "%s: length %lu, expected %lu\n", What, Length, Count);
    if (Count == Length)
        ok(memcmp(Buffer, Data, Length) == 0, "%s: value mismatch\n", What);
}


static
VOID
TestNFold(VOID)
{
    static const struct
    {
        PCSTR Input;
        ULONG Bits;
        PCSTR Output;
    } Vectors[] =
    {
        {"012345", 64, "be072631276b1955"},
        {"password", 56, "78a07b6caf85fa"},
        {"Rough Consensus, and Running Code", 64, "bb6ed30870b7f0e0"},
        {"password", 168, "59e4a8ca7c0385c3c37b3f6d2000247cb6e6bd5b3e"},
        {"MASSACHVSETTS INSTITVTE OF TECHNOLOGY", 192, "db3b0d8f0b061e603282b308a50841229ad798fab9540c1b"},
        {"Q", 168, "518a54a215a8452a518a54a215a8452a518a54a215"},
        {"ba", 168, "fb25d531ae8974499f52fd92ea9857c4ba24cf297e"},
        {"kerberos", 64, "6b65726265726f73"},
        {"kerberos", 128, "6b65726265726f737b9b5b2b93132b93"},
    };
    UCHAR Out[32];
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Vectors); Index++)
    {
        KrbNFold((const UCHAR *)Vectors[Index].Input,
                 (ULONG)strlen(Vectors[Index].Input),
                 Out,
                 Vectors[Index].Bits / 8);
        CheckHex(Out, Vectors[Index].Bits / 8, Vectors[Index].Output, "n-fold");
    }
}


static
VOID
TestStringToKey(VOID)
{
    static const UCHAR SaltBin[] = {0x12, 0x34, 0x56, 0x78, 0x78, 0x56, 0x34, 0x12};
    static const struct
    {
        ULONG Iterations;
        PCSTR Salt;
        BOOLEAN Binary;
        PCSTR Aes128;
        PCSTR Aes256;
    } Vectors[] =
    {
        {1, "ATHENA.MIT.EDUraeburn", FALSE,
         "42263c6e89f4fc28b8df68ee09799f15",
         "fe697b52bc0d3ce14432ba036a92e65bbb52280990a2fa27883998d72af30161"},
        {2, "ATHENA.MIT.EDUraeburn", FALSE,
         "c651bf29e2300ac27fa469d693bdda13",
         "a2e16d16b36069c135d5e9d2e25f896102685618b95914b467c67622225824ff"},
        {1200, "ATHENA.MIT.EDUraeburn", FALSE,
         "4c01cd46d632d01e6dbe230a01ed642a",
         "55a6ac740ad17b4846941051e1e8b0a7548d93b0ab30a8bc3ff16280382b8c2a"},
        {5, NULL, TRUE,
         "e9b23d52273747dd5c35cb55be619d8e",
         "97a4e786be20d81a382d5ebc96d5909cabcdadc87ca48f574504159f16c36e31"},
    };
    WCHAR PasswordBuffer[] = L"password";
    UNICODE_STRING Password;
    KRB_DATA Salt;
    KRB_DATA Params;
    UCHAR ParamBytes[4];
    KRB_KEY Key;
    ULONG Index;
    NTSTATUS Status;

    Password.Buffer = PasswordBuffer;
    Password.Length = (USHORT)(wcslen(PasswordBuffer) * sizeof(WCHAR));
    Password.MaximumLength = Password.Length;

    for (Index = 0; Index < ARRAYSIZE(Vectors); Index++)
    {
        if (Vectors[Index].Binary)
        {
            Salt.Data = (PUCHAR)SaltBin;
            Salt.Length = sizeof(SaltBin);
        }
        else
        {
            Salt.Data = (PUCHAR)Vectors[Index].Salt;
            Salt.Length = (ULONG)strlen(Vectors[Index].Salt);
        }

        ParamBytes[0] = (UCHAR)(Vectors[Index].Iterations >> 24);
        ParamBytes[1] = (UCHAR)(Vectors[Index].Iterations >> 16);
        ParamBytes[2] = (UCHAR)(Vectors[Index].Iterations >> 8);
        ParamBytes[3] = (UCHAR)Vectors[Index].Iterations;
        Params.Data = ParamBytes;
        Params.Length = sizeof(ParamBytes);

        Status = KrbStringToKey(KRB_ETYPE_AES128_SHA1, &Password, &Salt, &Params, &Key);
        ok(Status == STATUS_SUCCESS, "aes128 string-to-key failed 0x%lx\n", Status);
        if (NT_SUCCESS(Status))
            CheckHex(Key.Value, Key.Length, Vectors[Index].Aes128, "aes128 string-to-key");

        Status = KrbStringToKey(KRB_ETYPE_AES256_SHA1, &Password, &Salt, &Params, &Key);
        ok(Status == STATUS_SUCCESS, "aes256 string-to-key failed 0x%lx\n", Status);
        if (NT_SUCCESS(Status))
            CheckHex(Key.Value, Key.Length, Vectors[Index].Aes256, "aes256 string-to-key");
    }
}


static
VOID
TestStringToKey8009(VOID)
{
    static const UCHAR SaltBytes[] =
    {
        0x10, 0xDF, 0x9D, 0xD7, 0x83, 0xE5, 0xBC, 0x8A, 0xCE, 0xA1, 0x73, 0x0E, 0x74, 0x35, 0x5F, 0x61,
        'A', 'T', 'H', 'E', 'N', 'A', '.', 'M', 'I', 'T', '.', 'E', 'D', 'U',
        'r', 'a', 'e', 'b', 'u', 'r', 'n'
    };
    WCHAR PasswordBuffer[] = L"password";
    UNICODE_STRING Password;
    KRB_DATA Salt;
    KRB_KEY Key;
    NTSTATUS Status;

    Password.Buffer = PasswordBuffer;
    Password.Length = (USHORT)(wcslen(PasswordBuffer) * sizeof(WCHAR));
    Password.MaximumLength = Password.Length;
    Salt.Data = (PUCHAR)SaltBytes;
    Salt.Length = sizeof(SaltBytes);

    Status = KrbStringToKey(KRB_ETYPE_AES128_SHA256, &Password, &Salt, NULL, &Key);
    ok(Status == STATUS_SUCCESS, "aes128-sha256 string-to-key failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        CheckHex(Key.Value, Key.Length, "089bca48b105ea6ea77ca5d2f39dc5e7", "aes128-sha256 string-to-key");

    Status = KrbStringToKey(KRB_ETYPE_AES256_SHA384, &Password, &Salt, NULL, &Key);
    ok(Status == STATUS_SUCCESS, "aes256-sha384 string-to-key failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        CheckHex(Key.Value,
                 Key.Length,
                 "45bd806dbf6a833a9cffc1c94589a222367a79bc21c413718906e9f578a78467",
                 "aes256-sha384 string-to-key");
    }
}


static
VOID
TestDerive8009(VOID)
{
    static const UCHAR Data[21] =
    {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20
    };
    KRB_KEY Key;
    UCHAR Out[32];
    UCHAR Checksum[KRB_MAX_CHECKSUM_SIZE];
    ULONG Length;
    NTSTATUS Status;

    Key.EType = KRB_ETYPE_AES128_SHA256;
    Key.Length = ParseHex("3705d96080c17728a0e800eab6e0d23c", Key.Value, sizeof(Key.Value));

    Status = KrbDeriveKey(&Key, 2, 0x99, Out, 16);
    ok(Status == STATUS_SUCCESS, "Kc failed 0x%lx\n", Status);
    CheckHex(Out, 16, "b31a018a48f54776f403e9a396325dc3", "aes128-sha256 Kc");
    Status = KrbDeriveKey(&Key, 2, 0xAA, Out, 16);
    ok(Status == STATUS_SUCCESS, "Ke failed 0x%lx\n", Status);
    CheckHex(Out, 16, "9b197dd1e8c5609d6e67c3e37c62c72e", "aes128-sha256 Ke");
    Status = KrbDeriveKey(&Key, 2, 0x55, Out, 16);
    ok(Status == STATUS_SUCCESS, "Ki failed 0x%lx\n", Status);
    CheckHex(Out, 16, "9fda0e56ab2d85e1569a688696c26a6c", "aes128-sha256 Ki");

    Status = KrbChecksum(&Key, KRB_CKSUM_HMAC_SHA256_AES128, 2, Data, sizeof(Data), Checksum, &Length);
    ok(Status == STATUS_SUCCESS, "checksum failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        CheckHex(Checksum, Length, "d78367186643d67b411cba9139fc1dee", "aes128-sha256 checksum");

    Key.EType = KRB_ETYPE_AES256_SHA384;
    Key.Length = ParseHex("6d404d37faf79f9df0d33568d320669800eb4836472ea8a026d16b7182460c52",
                          Key.Value,
                          sizeof(Key.Value));

    Status = KrbDeriveKey(&Key, 2, 0x99, Out, 24);
    ok(Status == STATUS_SUCCESS, "Kc failed 0x%lx\n", Status);
    CheckHex(Out, 24, "ef5718be86cc84963d8bbb5031e9f5c4ba41f28faf69e73d", "aes256-sha384 Kc");
    Status = KrbDeriveKey(&Key, 2, 0xAA, Out, 32);
    ok(Status == STATUS_SUCCESS, "Ke failed 0x%lx\n", Status);
    CheckHex(Out, 32, "56ab22bee63d82d7bc5227f6773f8ea7a5eb1c825160c38312980c442e5c7e49", "aes256-sha384 Ke");

    Status = KrbChecksum(&Key, KRB_CKSUM_HMAC_SHA384_AES256, 2, Data, sizeof(Data), Checksum, &Length);
    ok(Status == STATUS_SUCCESS, "checksum failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        CheckHex(Checksum, Length, "45ee791567eefca37f4ac1e0222de80d43c3bfa06699672a", "aes256-sha384 checksum");
}


static
VOID
TestDecrypt8009(VOID)
{
    UCHAR Cipher[64];
    ULONG Length;
    KRB_KEY Key;
    KRB_DATA Plain;
    NTSTATUS Status;

    /* Empty plaintexts from RFC 8009 appendix A */
    Key.EType = KRB_ETYPE_AES128_SHA256;
    Key.Length = ParseHex("3705d96080c17728a0e800eab6e0d23c", Key.Value, sizeof(Key.Value));
    Length = ParseHex("ef85fb890bb8472f4dab20394dca781dad877eda39d50c870c0d5a0a8e48c718",
                      Cipher,
                      sizeof(Cipher));
    Status = KrbDecrypt(&Key, 2, Cipher, Length, &Plain);
    ok(Status == STATUS_SUCCESS, "aes128-sha256 decrypt failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        ok(Plain.Length == 0, "plaintext length %lu\n", Plain.Length);
        KrbFreeData(&Plain);
    }

    Key.EType = KRB_ETYPE_AES256_SHA384;
    Key.Length = ParseHex("6d404d37faf79f9df0d33568d320669800eb4836472ea8a026d16b7182460c52",
                          Key.Value,
                          sizeof(Key.Value));
    Length = ParseHex("41f53fa5bfe7026d91faf9be959195a058707273a96a40f0a01960621ac612748b9bbfbe7eb4ce3c",
                      Cipher,
                      sizeof(Cipher));
    Status = KrbDecrypt(&Key, 2, Cipher, Length, &Plain);
    ok(Status == STATUS_SUCCESS, "aes256-sha384 decrypt failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        ok(Plain.Length == 0, "plaintext length %lu\n", Plain.Length);
        KrbFreeData(&Plain);
    }
}


static
VOID
TestCts(VOID)
{
    static const PCSTR Inputs[] =
    {
        "I would like the ",
        "I would like the General Gau's ",
        "I would like the General Gau's C",
        "I would like the General Gau's Chicken, please,",
    };
    static const PCSTR Outputs[] =
    {
        "c6353568f2bf8cb4d8a580362da7ff7f97",
        "fc00783e0efdb2c1d445d4c8eff7ed2297687268d6ecccc0c07b25e25ecfe5",
        "39312523a78662d5be7fcbcc98ebf5a897687268d6ecccc0c07b25e25ecfe584",
        "97687268d6ecccc0c07b25e25ecfe584b3fffd940c16a18c1b5549d2f838029e39312523a78662d5be7fcbcc98ebf5",
    };
    static const UCHAR KeyValue[16] =
    {
        'c', 'h', 'i', 'c', 'k', 'e', 'n', ' ', 't', 'e', 'r', 'i', 'y', 'a', 'k', 'i'
    };
    UCHAR Buffer[64];
    ULONG Length;
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < ARRAYSIZE(Inputs); Index++)
    {
        Length = (ULONG)strlen(Inputs[Index]);
        memcpy(Buffer, Inputs[Index], Length);

        Status = KrbAesCts(KeyValue, sizeof(KeyValue), TRUE, Buffer, Length);
        ok(Status == STATUS_SUCCESS, "CTS encrypt failed 0x%lx\n", Status);
        CheckHex(Buffer, Length, Outputs[Index], "CTS encrypt");

        Status = KrbAesCts(KeyValue, sizeof(KeyValue), FALSE, Buffer, Length);
        ok(Status == STATUS_SUCCESS, "CTS decrypt failed 0x%lx\n", Status);
        ok(memcmp(Buffer, Inputs[Index], Length) == 0, "CTS round trip %lu mismatch\n", Index);
    }
}


static
VOID
TestRoundTrip(VOID)
{
    static const LONG ETypes[] =
    {
        KRB_ETYPE_AES256_SHA1, KRB_ETYPE_AES128_SHA1, KRB_ETYPE_AES256_SHA384,
        KRB_ETYPE_AES128_SHA256, KRB_ETYPE_RC4_HMAC
    };
    static const char Message[] = "Kerberos round trip message of an odd length";
    UCHAR Checksum[KRB_MAX_CHECKSUM_SIZE];
    ULONG ChecksumLength;
    KRB_DATA Cipher;
    KRB_DATA Plain;
    KRB_KEY Key;
    ULONG Index;
    ULONG Size;
    NTSTATUS Status;

    for (Index = 0; Index < ARRAYSIZE(ETypes); Index++)
    {
        for (Size = 0; Size <= sizeof(Message); Size += 7)
        {
            Status = KrbRandomKey(ETypes[Index], &Key);
            ok(Status == STATUS_SUCCESS, "random key %ld failed 0x%lx\n", ETypes[Index], Status);
            if (!NT_SUCCESS(Status))
                continue;

            Status = KrbEncrypt(&Key, 11, Message, Size, &Cipher);
            ok(Status == STATUS_SUCCESS, "encrypt %ld failed 0x%lx\n", ETypes[Index], Status);
            if (!NT_SUCCESS(Status))
                continue;

            ok(Cipher.Length == KrbEncryptedLength(ETypes[Index], Size),
               "etype %ld cipher length %lu\n", ETypes[Index], Cipher.Length);

            Status = KrbDecrypt(&Key, 12, Cipher.Data, Cipher.Length, &Plain);
            ok(!NT_SUCCESS(Status), "etype %ld decrypted with the wrong usage\n", ETypes[Index]);
            if (NT_SUCCESS(Status))
                KrbFreeData(&Plain);

            Status = KrbDecrypt(&Key, 11, Cipher.Data, Cipher.Length, &Plain);
            ok(Status == STATUS_SUCCESS, "decrypt %ld failed 0x%lx\n", ETypes[Index], Status);
            if (NT_SUCCESS(Status))
            {
                ok(Plain.Length == Size && memcmp(Plain.Data, Message, Size) == 0,
                   "etype %ld round trip mismatch\n", ETypes[Index]);
                KrbFreeData(&Plain);
            }

            Cipher.Data[Cipher.Length - 1] ^= 1;
            Status = KrbDecrypt(&Key, 11, Cipher.Data, Cipher.Length, &Plain);
            ok(!NT_SUCCESS(Status), "etype %ld accepted a damaged cipher\n", ETypes[Index]);
            if (NT_SUCCESS(Status))
                KrbFreeData(&Plain);
            KrbFreeData(&Cipher);
        }

        Status = KrbChecksum(&Key, KrbChecksumForEType(ETypes[Index]), 17, Message, sizeof(Message),
                             Checksum, &ChecksumLength);
        ok(Status == STATUS_SUCCESS, "checksum %ld failed 0x%lx\n", ETypes[Index], Status);
        ok(ChecksumLength == KrbChecksumLength(KrbChecksumForEType(ETypes[Index])),
           "checksum %ld length %lu\n", ETypes[Index], ChecksumLength);
        Status = KrbVerifyChecksum(&Key, KrbChecksumForEType(ETypes[Index]), 17, Message, sizeof(Message),
                                   Checksum, ChecksumLength);
        ok(Status == STATUS_SUCCESS, "verify %ld failed 0x%lx\n", ETypes[Index], Status);
        Status = KrbVerifyChecksum(&Key, KrbChecksumForEType(ETypes[Index]), 6, Message, sizeof(Message),
                                   Checksum, ChecksumLength);
        ok(!NT_SUCCESS(Status), "verify %ld passed with the wrong usage\n", ETypes[Index]);
    }
}


static
VOID
TestRc4(VOID)
{
    WCHAR PasswordBuffer[] = L"foo";
    UNICODE_STRING Password;
    KRB_KEY Key;
    NTSTATUS Status;

    Password.Buffer = PasswordBuffer;
    Password.Length = (USHORT)(wcslen(PasswordBuffer) * sizeof(WCHAR));
    Password.MaximumLength = Password.Length;

    Status = KrbStringToKey(KRB_ETYPE_RC4_HMAC, &Password, NULL, NULL, &Key);
    ok(Status == STATUS_SUCCESS, "rc4 string-to-key failed 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        CheckHex(Key.Value, Key.Length, "ac8e657f83df82beea5d43bdaf7800cc", "rc4 string-to-key");
}


START_TEST(Crypto)
{
    NTSTATUS Status = KrbCryptoInitialize();

    ok(Status == STATUS_SUCCESS, "KrbCryptoInitialize failed 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    TestNFold();
    TestCts();
    TestStringToKey();
    TestStringToKey8009();
    TestDerive8009();
    TestDecrypt8009();
    TestRc4();
    TestRoundTrip();

    KrbCryptoShutdown();
}
