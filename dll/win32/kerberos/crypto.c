/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kerberos cryptosystems (RFC 3961, 3962, 4757 and 8009) over bcrypt
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <ntsecapi.h>
#include <bcrypt.h>

#include "krbcrypt.h"

#define KRB_AES_BLOCK       16
#define KRB_MAX_HASH        48

/* Derivation constants of RFC 3961 section 5.3 */
#define KRB_KIND_CHECKSUM   0x99
#define KRB_KIND_ENCRYPT    0xAA
#define KRB_KIND_INTEGRITY  0x55

typedef enum _KRB_ALG
{
    KrbAlgAes,
    KrbAlgHmacSha1,
    KrbAlgHmacSha256,
    KrbAlgHmacSha384,
    KrbAlgHmacMd5,
    KrbAlgMd5,
    KrbAlgMd4,
    KrbAlgRc4,
    KrbAlgCount
} KRB_ALG;

typedef enum _KRB_FAMILY
{
    KrbFamily3962,
    KrbFamily8009,
    KrbFamily4757
} KRB_FAMILY;

typedef struct _KRB_PROFILE
{
    LONG EType;
    LONG ChecksumType;
    KRB_FAMILY Family;
    KRB_ALG Mac;
    ULONG KeyLength;
    ULONG MacLength;
    ULONG Iterations;
    PCSTR Name;
} KRB_PROFILE, *PKRB_PROFILE;

static const KRB_PROFILE KrbProfiles[] =
{
    {KRB_ETYPE_AES256_SHA1, KRB_CKSUM_HMAC_SHA1_AES256, KrbFamily3962, KrbAlgHmacSha1, 32, 12, 4096, "aes256-cts-hmac-sha1-96"},
    {KRB_ETYPE_AES128_SHA1, KRB_CKSUM_HMAC_SHA1_AES128, KrbFamily3962, KrbAlgHmacSha1, 16, 12, 4096, "aes128-cts-hmac-sha1-96"},
    {KRB_ETYPE_AES256_SHA384, KRB_CKSUM_HMAC_SHA384_AES256, KrbFamily8009, KrbAlgHmacSha384, 32, 24, 32768, "aes256-cts-hmac-sha384-192"},
    {KRB_ETYPE_AES128_SHA256, KRB_CKSUM_HMAC_SHA256_AES128, KrbFamily8009, KrbAlgHmacSha256, 16, 16, 32768, "aes128-cts-hmac-sha256-128"},
    {KRB_ETYPE_RC4_HMAC, KRB_CKSUM_HMAC_MD5, KrbFamily4757, KrbAlgHmacMd5, 16, 16, 0, "rc4-hmac"},
};

static const struct
{
    PCWSTR Name;
    ULONG Flags;
} KrbAlgDesc[KrbAlgCount] =
{
    {BCRYPT_AES_ALGORITHM, 0},
    {BCRYPT_SHA1_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG},
    {BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG},
    {BCRYPT_SHA384_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG},
    {BCRYPT_MD5_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG},
    {BCRYPT_MD5_ALGORITHM, 0},
    {BCRYPT_MD4_ALGORITHM, 0},
    {BCRYPT_RC4_ALGORITHM, 0},
};

static BCRYPT_ALG_HANDLE KrbAlgHandle[KrbAlgCount];
static volatile LONG KrbCryptoState;

/* One piece of a scattered hash input */
typedef struct _KRB_PIECE
{
    const VOID *Data;
    ULONG Length;
} KRB_PIECE;


static
PVOID
KrbCryptAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size ? Size : 1);
}


static
VOID
KrbCryptFree(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Size)
{
    if (Buffer == NULL)
        return;

    SecureZeroMemory(Buffer, Size);
    HeapFree(GetProcessHeap(), 0, Buffer);
}


VOID
KrbFreeData(
    _Inout_ PKRB_DATA Data)
{
    KrbCryptFree(Data->Data, Data->Length);
    Data->Data = NULL;
    Data->Length = 0;
}


static
const KRB_PROFILE *
KrbFindProfile(
    _In_ LONG EType)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(KrbProfiles); Index++)
    {
        if (KrbProfiles[Index].EType == EType)
            return &KrbProfiles[Index];
    }

    return NULL;
}


static
const KRB_PROFILE *
KrbFindChecksumProfile(
    _In_ LONG ChecksumType)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(KrbProfiles); Index++)
    {
        if (KrbProfiles[Index].ChecksumType == ChecksumType)
            return &KrbProfiles[Index];
    }

    return NULL;
}


NTSTATUS
KrbCryptoInitialize(VOID)
{
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    for (;;)
    {
        LONG State = InterlockedCompareExchange(&KrbCryptoState, 1, 0);

        if (State == 2)
            return STATUS_SUCCESS;
        if (State == 0)
            break;
        Sleep(0);
    }

    for (Index = 0; Index < KrbAlgCount; Index++)
    {
        Status = BCryptOpenAlgorithmProvider(&KrbAlgHandle[Index],
                                             KrbAlgDesc[Index].Name,
                                             NULL,
                                             KrbAlgDesc[Index].Flags);
        if (!NT_SUCCESS(Status))
            break;
    }

    if (NT_SUCCESS(Status))
    {
        Status = BCryptSetProperty(KrbAlgHandle[KrbAlgAes],
                                   BCRYPT_CHAINING_MODE,
                                   (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                                   sizeof(BCRYPT_CHAIN_MODE_ECB),
                                   0);
    }

    if (!NT_SUCCESS(Status))
    {
        for (Index = 0; Index < KrbAlgCount; Index++)
        {
            if (KrbAlgHandle[Index] != NULL)
                BCryptCloseAlgorithmProvider(KrbAlgHandle[Index], 0);
            KrbAlgHandle[Index] = NULL;
        }

        InterlockedExchange(&KrbCryptoState, 0);
        return Status;
    }

    InterlockedExchange(&KrbCryptoState, 2);
    return STATUS_SUCCESS;
}


VOID
KrbCryptoShutdown(VOID)
{
    ULONG Index;

    if (InterlockedCompareExchange(&KrbCryptoState, 1, 2) != 2)
        return;

    for (Index = 0; Index < KrbAlgCount; Index++)
    {
        if (KrbAlgHandle[Index] != NULL)
            BCryptCloseAlgorithmProvider(KrbAlgHandle[Index], 0);
        KrbAlgHandle[Index] = NULL;
    }

    InterlockedExchange(&KrbCryptoState, 0);
}


BOOLEAN
KrbIsKnownEType(
    _In_ LONG EType)
{
    return KrbFindProfile(EType) != NULL;
}


ULONG
KrbKeyLength(
    _In_ LONG EType)
{
    const KRB_PROFILE *Profile = KrbFindProfile(EType);

    return Profile ? Profile->KeyLength : 0;
}


LONG
KrbChecksumForEType(
    _In_ LONG EType)
{
    const KRB_PROFILE *Profile = KrbFindProfile(EType);

    return Profile ? Profile->ChecksumType : 0;
}


ULONG
KrbChecksumLength(
    _In_ LONG ChecksumType)
{
    const KRB_PROFILE *Profile = KrbFindChecksumProfile(ChecksumType);

    return Profile ? Profile->MacLength : 0;
}


ULONG
KrbEncryptedLength(
    _In_ LONG EType,
    _In_ ULONG PlainLength)
{
    const KRB_PROFILE *Profile = KrbFindProfile(EType);

    if (Profile == NULL)
        return 0;

    if (Profile->Family == KrbFamily4757)
        return PlainLength + 8 + 16;

    return PlainLength + KRB_AES_BLOCK + Profile->MacLength;
}


ULONG
KrbDefaultIterations(
    _In_ LONG EType)
{
    const KRB_PROFILE *Profile = KrbFindProfile(EType);

    return Profile ? Profile->Iterations : 0;
}


BOOLEAN
KrbConstantTimeEqual(
    _In_reads_bytes_(Length) const UCHAR *A,
    _In_reads_bytes_(Length) const UCHAR *B,
    _In_ ULONG Length)
{
    UCHAR Diff = 0;
    ULONG Index;

    for (Index = 0; Index < Length; Index++)
        Diff |= A[Index] ^ B[Index];

    return Diff == 0;
}


NTSTATUS
KrbRandomBytes(
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    return BCryptGenRandom(NULL, Buffer, Length, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
}


/* Keyed or plain hash over a list of pieces */
static
NTSTATUS
KrbHashPieces(
    _In_ KRB_ALG Alg,
    _In_reads_bytes_opt_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_reads_(Count) const KRB_PIECE *Pieces,
    _In_ ULONG Count,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength)
{
    BCRYPT_HASH_HANDLE Hash = NULL;
    UCHAR Digest[KRB_MAX_HASH];
    ULONG DigestLength = 0;
    ULONG Result;
    ULONG Index;
    NTSTATUS Status;

    Status = KrbCryptoInitialize();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptGetProperty(KrbAlgHandle[Alg],
                               BCRYPT_HASH_LENGTH,
                               (PUCHAR)&DigestLength,
                               sizeof(DigestLength),
                               &Result,
                               0);
    if (!NT_SUCCESS(Status))
        return Status;
    if (DigestLength > sizeof(Digest) || OutLength > DigestLength)
        return STATUS_INVALID_PARAMETER;

    Status = BCryptCreateHash(KrbAlgHandle[Alg],
                              &Hash,
                              NULL,
                              0,
                              (PUCHAR)KeyValue,
                              KeyValue ? KeyLength : 0,
                              0);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Index = 0; Index < Count && NT_SUCCESS(Status); Index++)
    {
        if (Pieces[Index].Length != 0)
            Status = BCryptHashData(Hash, (PUCHAR)Pieces[Index].Data, Pieces[Index].Length, 0);
    }

    if (NT_SUCCESS(Status))
        Status = BCryptFinishHash(Hash, Digest, DigestLength, 0);

    BCryptDestroyHash(Hash);

    if (NT_SUCCESS(Status))
        RtlCopyMemory(Out, Digest, OutLength);

    SecureZeroMemory(Digest, sizeof(Digest));
    return Status;
}


NTSTATUS
KrbHmacMd5(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(Length1) const VOID *Data1,
    _In_ ULONG Length1,
    _In_reads_bytes_opt_(Length2) const VOID *Data2,
    _In_ ULONG Length2,
    _Out_writes_bytes_(16) PUCHAR Out)
{
    KRB_PIECE Pieces[2];

    Pieces[0].Data = Data1;
    Pieces[0].Length = Length1;
    Pieces[1].Data = Data2;
    Pieces[1].Length = Data2 ? Length2 : 0;

    return KrbHashPieces(KrbAlgHmacMd5, KeyValue, KeyLength, Pieces, 2, Out, 16);
}


NTSTATUS
KrbMd5(
    _In_reads_bytes_(Length1) const VOID *Data1,
    _In_ ULONG Length1,
    _In_reads_bytes_opt_(Length2) const VOID *Data2,
    _In_ ULONG Length2,
    _Out_writes_bytes_(16) PUCHAR Out)
{
    KRB_PIECE Pieces[2];

    Pieces[0].Data = Data1;
    Pieces[0].Length = Length1;
    Pieces[1].Data = Data2;
    Pieces[1].Length = Data2 ? Length2 : 0;

    return KrbHashPieces(KrbAlgMd5, NULL, 0, Pieces, 2, Out, 16);
}


NTSTATUS
KrbRc4(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _Inout_updates_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    BCRYPT_KEY_HANDLE Key = NULL;
    ULONG Result;
    NTSTATUS Status;

    Status = KrbCryptoInitialize();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptGenerateSymmetricKey(KrbAlgHandle[KrbAlgRc4],
                                        &Key,
                                        NULL,
                                        0,
                                        (PUCHAR)KeyValue,
                                        KeyLength,
                                        0);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Length != 0)
        Status = BCryptEncrypt(Key, Data, Length, NULL, NULL, 0, Data, Length, &Result, 0);

    BCryptDestroyKey(Key);
    return Status;
}


/* Runs whole AES blocks through ECB */
static
NTSTATUS
KrbAesBlocks(
    _In_ BCRYPT_KEY_HANDLE Key,
    _In_ BOOLEAN Encrypt,
    _In_reads_bytes_(Length) const UCHAR *In,
    _Out_writes_bytes_(Length) PUCHAR Out,
    _In_ ULONG Length)
{
    ULONG Result;

    if (Encrypt)
        return BCryptEncrypt(Key, (PUCHAR)In, Length, NULL, NULL, 0, Out, Length, &Result, 0);

    return BCryptDecrypt(Key, (PUCHAR)In, Length, NULL, NULL, 0, Out, Length, &Result, 0);
}


static
NTSTATUS
KrbAesOpen(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _Out_ BCRYPT_KEY_HANDLE *Key)
{
    NTSTATUS Status;

    *Key = NULL;

    Status = KrbCryptoInitialize();
    if (!NT_SUCCESS(Status))
        return Status;

    return BCryptGenerateSymmetricKey(KrbAlgHandle[KrbAlgAes],
                                      Key,
                                      NULL,
                                      0,
                                      (PUCHAR)KeyValue,
                                      KeyLength,
                                      0);
}


static
VOID
KrbXor(
    _Inout_updates_bytes_(Length) PUCHAR Target,
    _In_reads_bytes_(Length) const UCHAR *Source,
    _In_ ULONG Length)
{
    while (Length--)
        *Target++ ^= *Source++;
}


/*
 * CBC with ciphertext stealing and a zero IV, as RFC 3962 uses it.
 * One block is plain ECB, and the last two blocks trade places.
 */
NTSTATUS
KrbAesCts(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_ BOOLEAN Encrypt,
    _Inout_updates_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    BCRYPT_KEY_HANDLE Key;
    UCHAR Chain[KRB_AES_BLOCK];
    UCHAR Work[KRB_AES_BLOCK];
    UCHAR Next[KRB_AES_BLOCK];
    ULONG Blocks;
    ULONG Tail;
    ULONG Index;
    PUCHAR Last;
    PUCHAR Penult;
    NTSTATUS Status;

    if (Length < KRB_AES_BLOCK)
        return STATUS_INVALID_PARAMETER;

    Status = KrbAesOpen(KeyValue, KeyLength, &Key);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Length == KRB_AES_BLOCK)
    {
        Status = KrbAesBlocks(Key, Encrypt, Data, Data, KRB_AES_BLOCK);
        BCryptDestroyKey(Key);
        return Status;
    }

    Blocks = (Length + KRB_AES_BLOCK - 1) / KRB_AES_BLOCK;
    Tail = Length - (Blocks - 1) * KRB_AES_BLOCK;
    Penult = Data + (Blocks - 2) * KRB_AES_BLOCK;
    Last = Data + (Blocks - 1) * KRB_AES_BLOCK;
    RtlZeroMemory(Chain, sizeof(Chain));

    if (Encrypt)
    {
        /* Plain CBC up to and including the second to last block */
        for (Index = 0; Index + 1 < Blocks && NT_SUCCESS(Status); Index++)
        {
            PUCHAR Block = Data + Index * KRB_AES_BLOCK;

            KrbXor(Block, Chain, KRB_AES_BLOCK);
            Status = KrbAesBlocks(Key, TRUE, Block, Block, KRB_AES_BLOCK);
            RtlCopyMemory(Chain, Block, KRB_AES_BLOCK);
        }

        if (NT_SUCCESS(Status))
        {
            /* The padded final block chains off the stolen one */
            RtlZeroMemory(Work, sizeof(Work));
            RtlCopyMemory(Work, Last, Tail);
            KrbXor(Work, Chain, KRB_AES_BLOCK);
            Status = KrbAesBlocks(Key, TRUE, Work, Work, KRB_AES_BLOCK);
        }

        if (NT_SUCCESS(Status))
        {
            RtlCopyMemory(Penult, Work, KRB_AES_BLOCK);
            RtlCopyMemory(Last, Chain, Tail);
        }
    }
    else
    {
        for (Index = 0; Index + 2 < Blocks && NT_SUCCESS(Status); Index++)
        {
            PUCHAR Block = Data + Index * KRB_AES_BLOCK;

            RtlCopyMemory(Next, Block, KRB_AES_BLOCK);
            Status = KrbAesBlocks(Key, FALSE, Block, Block, KRB_AES_BLOCK);
            KrbXor(Block, Chain, KRB_AES_BLOCK);
            RtlCopyMemory(Chain, Next, KRB_AES_BLOCK);
        }

        if (NT_SUCCESS(Status))
            Status = KrbAesBlocks(Key, FALSE, Penult, Work, KRB_AES_BLOCK);

        if (NT_SUCCESS(Status))
        {
            /* Work holds the padded last plaintext XOR the stolen block */
            RtlCopyMemory(Next, Last, Tail);
            RtlCopyMemory(Next + Tail, Work + Tail, KRB_AES_BLOCK - Tail);
            for (Index = 0; Index < Tail; Index++)
                Last[Index] = Work[Index] ^ Next[Index];

            Status = KrbAesBlocks(Key, FALSE, Next, Penult, KRB_AES_BLOCK);
            if (NT_SUCCESS(Status))
                KrbXor(Penult, Chain, KRB_AES_BLOCK);
        }
    }

    BCryptDestroyKey(Key);
    SecureZeroMemory(Work, sizeof(Work));
    SecureZeroMemory(Next, sizeof(Next));
    SecureZeroMemory(Chain, sizeof(Chain));
    return Status;
}


static
UCHAR
KrbGetBit(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ ULONG Bit)
{
    Bit %= Length * 8;
    return (Data[Bit / 8] >> (7 - (Bit % 8))) & 1;
}


static
ULONG
KrbGcd(
    _In_ ULONG A,
    _In_ ULONG B)
{
    while (B != 0)
    {
        ULONG Rem = A % B;

        A = B;
        B = Rem;
    }

    return A;
}


/*
 * RFC 3961 n-fold. The input is repeated, each copy rotated 13 more
 * bits to the right, and the copies are added in ones complement.
 */
VOID
KrbNFold(
    _In_reads_bytes_(InLength) const UCHAR *In,
    _In_ ULONG InLength,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength)
{
    ULONG Total = InLength / KrbGcd(InLength, OutLength) * OutLength;
    ULONG Bits = InLength * 8;
    ULONG Sum[64];
    ULONG Chunk;
    ULONG Index;
    ULONG Carry;

    RtlZeroMemory(Sum, sizeof(Sum));
    if (OutLength > ARRAYSIZE(Sum))
        return;

    for (Chunk = 0; Chunk < Total; Chunk += OutLength)
    {
        for (Index = 0; Index < OutLength; Index++)
        {
            ULONG Position = Chunk + Index;
            ULONG Copy = Position / InLength;
            ULONG Rotation = (13 * Copy) % Bits;
            ULONG FirstBit = (Position % InLength) * 8;
            UCHAR Value = 0;
            ULONG Bit;

            /* Bit j of a copy is bit (j - rotation) of the input */
            for (Bit = 0; Bit < 8; Bit++)
            {
                Value <<= 1;
                Value |= KrbGetBit(In, InLength, FirstBit + Bit + Bits - Rotation);
            }

            Sum[Index] += Value;
        }
    }

    /* Propagate carries, wrapping the top one around to the bottom */
    do
    {
        Carry = 0;
        for (Index = OutLength; Index-- > 0;)
        {
            Sum[Index] += Carry;
            Carry = Sum[Index] >> 8;
            Sum[Index] &= 0xFF;
        }
        Sum[OutLength - 1] += Carry;
    } while (Carry != 0);

    for (Index = 0; Index < OutLength; Index++)
        Out[Index] = (UCHAR)Sum[Index];
}


/* RFC 3961 DR(), the AES encryption chain over the folded constant */
static
NTSTATUS
KrbDeriveRandom(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(ConstantLength) const UCHAR *Constant,
    _In_ ULONG ConstantLength,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength)
{
    BCRYPT_KEY_HANDLE Key;
    UCHAR Block[KRB_AES_BLOCK];
    ULONG Done = 0;
    NTSTATUS Status;

    Status = KrbAesOpen(KeyValue, KeyLength, &Key);
    if (!NT_SUCCESS(Status))
        return Status;

    KrbNFold(Constant, ConstantLength, Block, sizeof(Block));

    while (Done < OutLength && NT_SUCCESS(Status))
    {
        ULONG Take = min(OutLength - Done, (ULONG)sizeof(Block));

        Status = KrbAesBlocks(Key, TRUE, Block, Block, sizeof(Block));
        if (NT_SUCCESS(Status))
            RtlCopyMemory(Out + Done, Block, Take);
        Done += Take;
    }

    BCryptDestroyKey(Key);
    SecureZeroMemory(Block, sizeof(Block));
    return Status;
}


/* RFC 8009 KDF-HMAC-SHA2 with an empty context */
static
NTSTATUS
KrbKdfHmacSha2(
    _In_ KRB_ALG Alg,
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(LabelLength) const UCHAR *Label,
    _In_ ULONG LabelLength,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength)
{
    static const UCHAR Counter[4] = {0, 0, 0, 1};
    static const UCHAR Zero = 0;
    UCHAR BitLength[4];
    KRB_PIECE Pieces[4];
    ULONG Bits = OutLength * 8;

    BitLength[0] = (UCHAR)(Bits >> 24);
    BitLength[1] = (UCHAR)(Bits >> 16);
    BitLength[2] = (UCHAR)(Bits >> 8);
    BitLength[3] = (UCHAR)Bits;

    Pieces[0].Data = Counter;
    Pieces[0].Length = sizeof(Counter);
    Pieces[1].Data = Label;
    Pieces[1].Length = LabelLength;
    Pieces[2].Data = &Zero;
    Pieces[2].Length = 1;
    Pieces[3].Data = BitLength;
    Pieces[3].Length = sizeof(BitLength);

    return KrbHashPieces(Alg, KeyValue, KeyLength, Pieces, ARRAYSIZE(Pieces), Out, OutLength);
}


/* Length of a derived key of the given kind */
static
ULONG
KrbDerivedLength(
    _In_ const KRB_PROFILE *Profile,
    _In_ UCHAR Kind)
{
    if (Profile->Family == KrbFamily8009 && Kind != KRB_KIND_ENCRYPT)
        return Profile->MacLength;

    return Profile->KeyLength;
}


NTSTATUS
KrbDeriveKey(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_ UCHAR Kind,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength)
{
    const KRB_PROFILE *Profile = KrbFindProfile(Key->EType);
    UCHAR Constant[5];

    if (Profile == NULL || Profile->Family == KrbFamily4757)
        return STATUS_NOT_SUPPORTED;
    if (Key->Length != Profile->KeyLength)
        return STATUS_INVALID_PARAMETER;

    Constant[0] = (UCHAR)(Usage >> 24);
    Constant[1] = (UCHAR)(Usage >> 16);
    Constant[2] = (UCHAR)(Usage >> 8);
    Constant[3] = (UCHAR)Usage;
    Constant[4] = Kind;

    if (Profile->Family == KrbFamily8009)
    {
        return KrbKdfHmacSha2(Profile->Mac,
                              Key->Value,
                              Key->Length,
                              Constant,
                              sizeof(Constant),
                              Out,
                              OutLength);
    }

    return KrbDeriveRandom(Key->Value, Key->Length, Constant, sizeof(Constant), Out, OutLength);
}


static
NTSTATUS
KrbPasswordToUtf8(
    _In_ const UNICODE_STRING *Password,
    _Out_ PKRB_DATA Utf8)
{
    int Needed;

    Utf8->Data = NULL;
    Utf8->Length = 0;

    if (Password->Length == 0)
    {
        Utf8->Data = KrbCryptAlloc(1);
        return Utf8->Data ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }

    Needed = WideCharToMultiByte(CP_UTF8,
                                 0,
                                 Password->Buffer,
                                 Password->Length / sizeof(WCHAR),
                                 NULL,
                                 0,
                                 NULL,
                                 NULL);
    if (Needed <= 0)
        return STATUS_INVALID_PARAMETER;

    Utf8->Data = KrbCryptAlloc(Needed);
    if (Utf8->Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    WideCharToMultiByte(CP_UTF8,
                        0,
                        Password->Buffer,
                        Password->Length / sizeof(WCHAR),
                        (LPSTR)Utf8->Data,
                        Needed,
                        NULL,
                        NULL);
    Utf8->Length = (ULONG)Needed;
    return STATUS_SUCCESS;
}


NTSTATUS
KrbStringToKey(
    _In_ LONG EType,
    _In_ const UNICODE_STRING *Password,
    _In_opt_ const KRB_DATA *Salt,
    _In_opt_ const KRB_DATA *Params,
    _Out_ PKRB_KEY Key)
{
    static const UCHAR Kerberos[] = "kerberos";
    const KRB_PROFILE *Profile = KrbFindProfile(EType);
    UCHAR Seed[KRB_MAX_KEY_SIZE];
    KRB_DATA Utf8;
    KRB_DATA FullSalt;
    ULONG Iterations;
    ULONG NameLength;
    NTSTATUS Status;

    RtlZeroMemory(Key, sizeof(*Key));
    if (Profile == NULL)
        return STATUS_NOT_SUPPORTED;

    Status = KrbCryptoInitialize();
    if (!NT_SUCCESS(Status))
        return Status;

    if (Profile->Family == KrbFamily4757)
    {
        KRB_PIECE Piece;

        Piece.Data = Password->Buffer;
        Piece.Length = Password->Length;
        Status = KrbHashPieces(KrbAlgMd4, NULL, 0, &Piece, 1, Key->Value, 16);
        if (NT_SUCCESS(Status))
        {
            Key->EType = EType;
            Key->Length = 16;
        }
        return Status;
    }

    Iterations = Profile->Iterations;
    if (Params != NULL && Params->Length != 0)
    {
        if (Params->Length != 4)
            return STATUS_INVALID_PARAMETER;

        Iterations = ((ULONG)Params->Data[0] << 24) | ((ULONG)Params->Data[1] << 16) |
                     ((ULONG)Params->Data[2] << 8) | Params->Data[3];
        if (Iterations == 0)
            return STATUS_INVALID_PARAMETER;
    }

    Status = KrbPasswordToUtf8(Password, &Utf8);
    if (!NT_SUCCESS(Status))
        return Status;

    /* RFC 8009 prefixes the salt with the enctype name and a zero */
    NameLength = (Profile->Family == KrbFamily8009) ? (ULONG)strlen(Profile->Name) + 1 : 0;
    FullSalt.Length = NameLength + (Salt ? Salt->Length : 0);
    FullSalt.Data = KrbCryptAlloc(FullSalt.Length);
    if (FullSalt.Data == NULL)
    {
        KrbFreeData(&Utf8);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (NameLength != 0)
        RtlCopyMemory(FullSalt.Data, Profile->Name, NameLength);
    if (Salt != NULL && Salt->Length != 0)
        RtlCopyMemory(FullSalt.Data + NameLength, Salt->Data, Salt->Length);

    Status = BCryptDeriveKeyPBKDF2(KrbAlgHandle[Profile->Family == KrbFamily8009 ? Profile->Mac : KrbAlgHmacSha1],
                                   Utf8.Data,
                                   Utf8.Length,
                                   FullSalt.Data,
                                   FullSalt.Length,
                                   Iterations,
                                   Seed,
                                   Profile->KeyLength,
                                   0);
    KrbFreeData(&Utf8);
    KrbFreeData(&FullSalt);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Profile->Family == KrbFamily8009)
    {
        Status = KrbKdfHmacSha2(Profile->Mac,
                                Seed,
                                Profile->KeyLength,
                                Kerberos,
                                sizeof(Kerberos) - 1,
                                Key->Value,
                                Profile->KeyLength);
    }
    else
    {
        Status = KrbDeriveRandom(Seed,
                                 Profile->KeyLength,
                                 Kerberos,
                                 sizeof(Kerberos) - 1,
                                 Key->Value,
                                 Profile->KeyLength);
    }

    SecureZeroMemory(Seed, sizeof(Seed));
    if (NT_SUCCESS(Status))
    {
        Key->EType = EType;
        Key->Length = Profile->KeyLength;
    }
    return Status;
}


NTSTATUS
KrbRandomKey(
    _In_ LONG EType,
    _Out_ PKRB_KEY Key)
{
    const KRB_PROFILE *Profile = KrbFindProfile(EType);
    NTSTATUS Status;

    RtlZeroMemory(Key, sizeof(*Key));
    if (Profile == NULL)
        return STATUS_NOT_SUPPORTED;

    Status = KrbRandomBytes(Key->Value, Profile->KeyLength);
    if (NT_SUCCESS(Status))
    {
        Key->EType = EType;
        Key->Length = Profile->KeyLength;
    }
    return Status;
}


/* RFC 4757 maps a few usages onto the numbers Windows 2000 used */
static
ULONG
KrbRc4Usage(
    _In_ ULONG Usage)
{
    if (Usage == KRB_USAGE_AS_REP || Usage == KRB_USAGE_TGS_REP_SUBKEY)
        return KRB_USAGE_TGS_REP_SESSION;
    if (Usage == KRB_USAGE_ACCEPTOR_SIGN)
        return 13;
    return Usage;
}


static
NTSTATUS
KrbRc4Encrypt(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const UCHAR *Plain,
    _In_ ULONG Length,
    _Out_ PKRB_DATA Cipher)
{
    UCHAR Salt[4];
    UCHAR K1[16];
    UCHAR K3[16];
    PUCHAR Out;
    ULONG MsUsage = KrbRc4Usage(Usage);
    NTSTATUS Status;

    Out = KrbCryptAlloc(16 + 8 + Length);
    if (Out == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Salt[0] = (UCHAR)MsUsage;
    Salt[1] = (UCHAR)(MsUsage >> 8);
    Salt[2] = (UCHAR)(MsUsage >> 16);
    Salt[3] = (UCHAR)(MsUsage >> 24);

    Status = KrbRandomBytes(Out + 16, 8);
    if (NT_SUCCESS(Status))
    {
        if (Length != 0)
            RtlCopyMemory(Out + 24, Plain, Length);
        Status = KrbHmacMd5(Key->Value, Key->Length, Salt, sizeof(Salt), NULL, 0, K1);
    }
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(K1, sizeof(K1), Out + 16, 8 + Length, NULL, 0, Out);
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(K1, sizeof(K1), Out, 16, NULL, 0, K3);
    if (NT_SUCCESS(Status))
        Status = KrbRc4(K3, sizeof(K3), Out + 16, 8 + Length);

    SecureZeroMemory(K1, sizeof(K1));
    SecureZeroMemory(K3, sizeof(K3));

    if (!NT_SUCCESS(Status))
    {
        KrbCryptFree(Out, 16 + 8 + Length);
        return Status;
    }

    Cipher->Data = Out;
    Cipher->Length = 16 + 8 + Length;
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbRc4Decrypt(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const UCHAR *Cipher,
    _In_ ULONG Length,
    _Out_ PKRB_DATA Plain)
{
    UCHAR Salt[4];
    UCHAR K1[16];
    UCHAR K3[16];
    UCHAR Check[16];
    PUCHAR Work;
    ULONG MsUsage = KrbRc4Usage(Usage);
    NTSTATUS Status;

    if (Length < 16 + 8)
        return STATUS_INVALID_PARAMETER;

    Work = KrbCryptAlloc(Length - 16);
    if (Work == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Work, Cipher + 16, Length - 16);
    Salt[0] = (UCHAR)MsUsage;
    Salt[1] = (UCHAR)(MsUsage >> 8);
    Salt[2] = (UCHAR)(MsUsage >> 16);
    Salt[3] = (UCHAR)(MsUsage >> 24);

    Status = KrbHmacMd5(Key->Value, Key->Length, Salt, sizeof(Salt), NULL, 0, K1);
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(K1, sizeof(K1), Cipher, 16, NULL, 0, K3);
    if (NT_SUCCESS(Status))
        Status = KrbRc4(K3, sizeof(K3), Work, Length - 16);
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(K1, sizeof(K1), Work, Length - 16, NULL, 0, Check);
    if (NT_SUCCESS(Status) && !KrbConstantTimeEqual(Check, Cipher, 16))
        Status = STATUS_WRONG_PASSWORD;

    SecureZeroMemory(K1, sizeof(K1));
    SecureZeroMemory(K3, sizeof(K3));

    if (!NT_SUCCESS(Status))
    {
        KrbCryptFree(Work, Length - 16);
        return Status;
    }

    /* Drop the confounder in place */
    RtlMoveMemory(Work, Work + 8, Length - 24);
    Plain->Data = Work;
    Plain->Length = Length - 24;
    return STATUS_SUCCESS;
}


NTSTATUS
KrbEncrypt(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Plain,
    _In_ ULONG Length,
    _Out_ PKRB_DATA Cipher)
{
    const KRB_PROFILE *Profile = KrbFindProfile(Key->EType);
    UCHAR Ke[KRB_MAX_KEY_SIZE];
    UCHAR Ki[KRB_MAX_HASH];
    UCHAR Mac[KRB_MAX_HASH];
    KRB_PIECE Pieces[2];
    static const UCHAR ZeroIv[KRB_AES_BLOCK] = {0};
    ULONG KiLength;
    ULONG Total;
    PUCHAR Out;
    NTSTATUS Status;

    Cipher->Data = NULL;
    Cipher->Length = 0;

    if (Profile == NULL)
        return STATUS_NOT_SUPPORTED;
    if (Key->Length != Profile->KeyLength)
        return STATUS_INVALID_PARAMETER;

    if (Profile->Family == KrbFamily4757)
        return KrbRc4Encrypt(Key, Usage, Plain, Length, Cipher);

    Total = KRB_AES_BLOCK + Length + Profile->MacLength;
    Out = KrbCryptAlloc(Total);
    if (Out == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KiLength = KrbDerivedLength(Profile, KRB_KIND_INTEGRITY);

    Status = KrbRandomBytes(Out, KRB_AES_BLOCK);
    if (NT_SUCCESS(Status))
    {
        if (Length != 0)
            RtlCopyMemory(Out + KRB_AES_BLOCK, Plain, Length);
        Status = KrbDeriveKey(Key, Usage, KRB_KIND_ENCRYPT, Ke, Profile->KeyLength);
    }
    if (NT_SUCCESS(Status))
        Status = KrbDeriveKey(Key, Usage, KRB_KIND_INTEGRITY, Ki, KiLength);

    /* RFC 3962 MACs the plaintext, RFC 8009 the IV and ciphertext */
    if (NT_SUCCESS(Status) && Profile->Family == KrbFamily3962)
    {
        Pieces[0].Data = Out;
        Pieces[0].Length = KRB_AES_BLOCK + Length;
        Status = KrbHashPieces(Profile->Mac, Ki, KiLength, Pieces, 1, Mac, Profile->MacLength);
    }
    if (NT_SUCCESS(Status))
        Status = KrbAesCts(Ke, Profile->KeyLength, TRUE, Out, KRB_AES_BLOCK + Length);
    if (NT_SUCCESS(Status) && Profile->Family == KrbFamily8009)
    {
        Pieces[0].Data = ZeroIv;
        Pieces[0].Length = sizeof(ZeroIv);
        Pieces[1].Data = Out;
        Pieces[1].Length = KRB_AES_BLOCK + Length;
        Status = KrbHashPieces(Profile->Mac, Ki, KiLength, Pieces, 2, Mac, Profile->MacLength);
    }

    if (NT_SUCCESS(Status))
        RtlCopyMemory(Out + KRB_AES_BLOCK + Length, Mac, Profile->MacLength);

    SecureZeroMemory(Ke, sizeof(Ke));
    SecureZeroMemory(Ki, sizeof(Ki));
    SecureZeroMemory(Mac, sizeof(Mac));

    if (!NT_SUCCESS(Status))
    {
        KrbCryptFree(Out, Total);
        return Status;
    }

    Cipher->Data = Out;
    Cipher->Length = Total;
    return STATUS_SUCCESS;
}


NTSTATUS
KrbDecrypt(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Cipher,
    _In_ ULONG Length,
    _Out_ PKRB_DATA Plain)
{
    const KRB_PROFILE *Profile = KrbFindProfile(Key->EType);
    const UCHAR *In = Cipher;
    UCHAR Ke[KRB_MAX_KEY_SIZE];
    UCHAR Ki[KRB_MAX_HASH];
    UCHAR Mac[KRB_MAX_HASH];
    KRB_PIECE Pieces[2];
    static const UCHAR ZeroIv[KRB_AES_BLOCK] = {0};
    ULONG KiLength;
    ULONG Body;
    PUCHAR Work;
    NTSTATUS Status;

    Plain->Data = NULL;
    Plain->Length = 0;

    if (Profile == NULL)
        return STATUS_NOT_SUPPORTED;
    if (Key->Length != Profile->KeyLength)
        return STATUS_INVALID_PARAMETER;

    if (Profile->Family == KrbFamily4757)
        return KrbRc4Decrypt(Key, Usage, Cipher, Length, Plain);

    if (Length < KRB_AES_BLOCK + Profile->MacLength)
        return STATUS_INVALID_PARAMETER;

    Body = Length - Profile->MacLength;
    Work = KrbCryptAlloc(Body);
    if (Work == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Work, In, Body);
    KiLength = KrbDerivedLength(Profile, KRB_KIND_INTEGRITY);

    Status = KrbDeriveKey(Key, Usage, KRB_KIND_ENCRYPT, Ke, Profile->KeyLength);
    if (NT_SUCCESS(Status))
        Status = KrbDeriveKey(Key, Usage, KRB_KIND_INTEGRITY, Ki, KiLength);

    if (NT_SUCCESS(Status) && Profile->Family == KrbFamily8009)
    {
        Pieces[0].Data = ZeroIv;
        Pieces[0].Length = sizeof(ZeroIv);
        Pieces[1].Data = In;
        Pieces[1].Length = Body;
        Status = KrbHashPieces(Profile->Mac, Ki, KiLength, Pieces, 2, Mac, Profile->MacLength);
        if (NT_SUCCESS(Status) && !KrbConstantTimeEqual(Mac, In + Body, Profile->MacLength))
            Status = STATUS_WRONG_PASSWORD;
    }

    if (NT_SUCCESS(Status))
        Status = KrbAesCts(Ke, Profile->KeyLength, FALSE, Work, Body);

    if (NT_SUCCESS(Status) && Profile->Family == KrbFamily3962)
    {
        Pieces[0].Data = Work;
        Pieces[0].Length = Body;
        Status = KrbHashPieces(Profile->Mac, Ki, KiLength, Pieces, 1, Mac, Profile->MacLength);
        if (NT_SUCCESS(Status) && !KrbConstantTimeEqual(Mac, In + Body, Profile->MacLength))
            Status = STATUS_WRONG_PASSWORD;
    }

    SecureZeroMemory(Ke, sizeof(Ke));
    SecureZeroMemory(Ki, sizeof(Ki));

    if (!NT_SUCCESS(Status))
    {
        KrbCryptFree(Work, Body);
        return Status;
    }

    RtlMoveMemory(Work, Work + KRB_AES_BLOCK, Body - KRB_AES_BLOCK);
    Plain->Data = Work;
    Plain->Length = Body - KRB_AES_BLOCK;
    return STATUS_SUCCESS;
}


NTSTATUS
KrbChecksum(
    _In_ const KRB_KEY *Key,
    _In_ LONG ChecksumType,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(KRB_MAX_CHECKSUM_SIZE) PUCHAR Checksum,
    _Out_ PULONG ChecksumLength)
{
    const KRB_PROFILE *Profile = KrbFindChecksumProfile(ChecksumType);
    UCHAR Kc[KRB_MAX_HASH];
    KRB_PIECE Piece;
    ULONG KcLength;
    NTSTATUS Status;

    *ChecksumLength = 0;
    if (Profile == NULL)
        return STATUS_NOT_SUPPORTED;

    if (Profile->Family == KrbFamily4757)
    {
        static const UCHAR Signature[] = "signaturekey";
        UCHAR Ksign[16];
        UCHAR Inner[16];
        UCHAR Salt[4];
        ULONG MsUsage = KrbRc4Usage(Usage);

        /* HMAC-MD5 works with any session key, also an AES one */
        Salt[0] = (UCHAR)MsUsage;
        Salt[1] = (UCHAR)(MsUsage >> 8);
        Salt[2] = (UCHAR)(MsUsage >> 16);
        Salt[3] = (UCHAR)(MsUsage >> 24);

        Status = KrbHmacMd5(Key->Value, Key->Length, Signature, sizeof(Signature), NULL, 0, Ksign);
        if (NT_SUCCESS(Status))
            Status = KrbMd5(Salt, sizeof(Salt), Data, Length, Inner);
        if (NT_SUCCESS(Status))
            Status = KrbHmacMd5(Ksign, sizeof(Ksign), Inner, sizeof(Inner), NULL, 0, Checksum);
        if (NT_SUCCESS(Status))
            *ChecksumLength = 16;

        SecureZeroMemory(Ksign, sizeof(Ksign));
        return Status;
    }

    /* The keyed AES checksums need a key of the matching type */
    if (Key->EType != Profile->EType)
        return STATUS_INVALID_PARAMETER;

    KcLength = KrbDerivedLength(Profile, KRB_KIND_CHECKSUM);
    Status = KrbDeriveKey(Key, Usage, KRB_KIND_CHECKSUM, Kc, KcLength);
    if (NT_SUCCESS(Status))
    {
        Piece.Data = Data;
        Piece.Length = Length;
        Status = KrbHashPieces(Profile->Mac, Kc, KcLength, &Piece, 1, Checksum, Profile->MacLength);
    }

    SecureZeroMemory(Kc, sizeof(Kc));
    if (NT_SUCCESS(Status))
        *ChecksumLength = Profile->MacLength;
    return Status;
}


NTSTATUS
KrbVerifyChecksum(
    _In_ const KRB_KEY *Key,
    _In_ LONG ChecksumType,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _In_reads_bytes_(ChecksumLength) const UCHAR *Checksum,
    _In_ ULONG ChecksumLength)
{
    UCHAR Expected[KRB_MAX_CHECKSUM_SIZE];
    ULONG ExpectedLength;
    NTSTATUS Status;

    Status = KrbChecksum(Key, ChecksumType, Usage, Data, Length, Expected, &ExpectedLength);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ExpectedLength != ChecksumLength ||
        !KrbConstantTimeEqual(Expected, Checksum, ChecksumLength))
    {
        return SEC_E_MESSAGE_ALTERED;
    }

    return STATUS_SUCCESS;
}
