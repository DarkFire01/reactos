/*
 * PROJECT:     ReactOS crypt32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     PKCS #12 (PFX) blob parser and password based decryption
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include <stdarg.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wincrypt.h>
#include <bcrypt.h>

#include "pkcs12.h"

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#define PFX_MAX_DEPTH          24
#define PFX_MAX_ITERATIONS     10000000
#define PFX_MAX_HASH           64
#define PFX_MAX_BLOCK          128

/* DER tags used below */
#define TAG_INTEGER            0x02
#define TAG_OCTET_STRING       0x04
#define TAG_OID                0x06
#define TAG_UTF8_STRING        0x0C
#define TAG_PRINTABLE_STRING   0x13
#define TAG_T61_STRING         0x14
#define TAG_IA5_STRING         0x16
#define TAG_UNIVERSAL_STRING   0x1C
#define TAG_BMP_STRING         0x1E
#define TAG_SEQUENCE           0x30
#define TAG_SET                0x31
#define TAG_CONTEXT_0          0xA0
#define TAG_CONTEXT_0_PRIM     0x80
#define TAG_CONSTRUCTED        0x20

/* Object identifiers this parser recognizes */
#define OID_PKCS7_DATA             "1.2.840.113549.1.7.1"
#define OID_PKCS7_ENCRYPTED        "1.2.840.113549.1.7.6"
#define OID_BAG_KEY                "1.2.840.113549.1.12.10.1.1"
#define OID_BAG_SHROUDED_KEY       "1.2.840.113549.1.12.10.1.2"
#define OID_BAG_CERT               "1.2.840.113549.1.12.10.1.3"
#define OID_BAG_SAFE_CONTENTS      "1.2.840.113549.1.12.10.1.6"
#define OID_CERT_X509              "1.2.840.113549.1.9.22.1"
#define OID_PBE_PREFIX             "1.2.840.113549.1.12.1."
#define OID_HMAC_SHA1              "1.2.840.113549.2.7"
#define OID_HMAC_SHA256            "1.2.840.113549.2.9"
#define OID_HMAC_SHA384            "1.2.840.113549.2.10"
#define OID_HMAC_SHA512            "1.2.840.113549.2.11"
#define OID_SHA1                   "1.3.14.3.2.26"
#define OID_SHA256                 "2.16.840.1.101.3.4.2.1"
#define OID_SHA384                 "2.16.840.1.101.3.4.2.2"
#define OID_SHA512                 "2.16.840.1.101.3.4.2.3"
#define OID_AES128_CBC             "2.16.840.1.101.3.4.1.2"
#define OID_AES192_CBC             "2.16.840.1.101.3.4.1.22"
#define OID_AES256_CBC             "2.16.840.1.101.3.4.1.42"

/* PKCS #12 key derivation purposes */
#define KDF_ID_KEY             1
#define KDF_ID_IV              2
#define KDF_ID_MAC             3

typedef struct _DER_NODE
{
    const BYTE *Start;
    BYTE Tag;
    const BYTE *Value;
    DWORD Length;
    const BYTE *Next;
} DER_NODE, *PDER_NODE;

typedef struct _DER_CURSOR
{
    const BYTE *Position;
    const BYTE *End;
    ULONG Depth;
} DER_CURSOR, *PDER_CURSOR;

typedef struct _PFX_PARSE_STATE
{
    PCWSTR Password;
    DWORD PasswordBytes;
    DWORD Flags;
    PPFX_CONTENTS Contents;
} PFX_PARSE_STATE, *PPFX_PARSE_STATE;

/* RC2 key schedule permutation from RFC 2268 */
static const BYTE Rc2PiTable[256] =
{
    0xD9, 0x78, 0xF9, 0xC4, 0x19, 0xDD, 0xB5, 0xED, 0x28, 0xE9, 0xFD, 0x79, 0x4A, 0xA0, 0xD8, 0x9D,
    0xC6, 0x7E, 0x37, 0x83, 0x2B, 0x76, 0x53, 0x8E, 0x62, 0x4C, 0x64, 0x88, 0x44, 0x8B, 0xFB, 0xA2,
    0x17, 0x9A, 0x59, 0xF5, 0x87, 0xB3, 0x4F, 0x13, 0x61, 0x45, 0x6D, 0x8D, 0x09, 0x81, 0x7D, 0x32,
    0xBD, 0x8F, 0x40, 0xEB, 0x86, 0xB7, 0x7B, 0x0B, 0xF0, 0x95, 0x21, 0x22, 0x5C, 0x6B, 0x4E, 0x82,
    0x54, 0xD6, 0x65, 0x93, 0xCE, 0x60, 0xB2, 0x1C, 0x73, 0x56, 0xC0, 0x14, 0xA7, 0x8C, 0xF1, 0xDC,
    0x12, 0x75, 0xCA, 0x1F, 0x3B, 0xBE, 0xE4, 0xD1, 0x42, 0x3D, 0xD4, 0x30, 0xA3, 0x3C, 0xB6, 0x26,
    0x6F, 0xBF, 0x0E, 0xDA, 0x46, 0x69, 0x07, 0x57, 0x27, 0xF2, 0x1D, 0x9B, 0xBC, 0x94, 0x43, 0x03,
    0xF8, 0x11, 0xC7, 0xF6, 0x90, 0xEF, 0x3E, 0xE7, 0x06, 0xC3, 0xD5, 0x2F, 0xC8, 0x66, 0x1E, 0xD7,
    0x08, 0xE8, 0xEA, 0xDE, 0x80, 0x52, 0xEE, 0xF7, 0x84, 0xAA, 0x72, 0xAC, 0x35, 0x4D, 0x6A, 0x2A,
    0x96, 0x1A, 0xD2, 0x71, 0x5A, 0x15, 0x49, 0x74, 0x4B, 0x9F, 0xD0, 0x5E, 0x04, 0x18, 0xA4, 0xEC,
    0xC2, 0xE0, 0x41, 0x6E, 0x0F, 0x51, 0xCB, 0xCC, 0x24, 0x91, 0xAF, 0x50, 0xA1, 0xF4, 0x70, 0x39,
    0x99, 0x7C, 0x3A, 0x85, 0x23, 0xB8, 0xB4, 0x7A, 0xFC, 0x02, 0x36, 0x5B, 0x25, 0x55, 0x97, 0x31,
    0x2D, 0x5D, 0xFA, 0x98, 0xE3, 0x8A, 0x92, 0xAE, 0x05, 0xDF, 0x29, 0x10, 0x67, 0x6C, 0xBA, 0xC9,
    0xD3, 0x00, 0xE6, 0xCF, 0xE1, 0x9E, 0xA8, 0x2C, 0x63, 0x16, 0x01, 0x3F, 0x58, 0xE2, 0x89, 0xA9,
    0x0D, 0x38, 0x34, 0x1B, 0xAB, 0x33, 0xFF, 0xB0, 0xBB, 0x48, 0x0C, 0x5F, 0xB9, 0xB1, 0xCD, 0x2E,
    0xC5, 0xF3, 0xDB, 0x47, 0xE5, 0xA5, 0x9C, 0x77, 0x0A, 0xA6, 0x20, 0x68, 0xFE, 0x7F, 0xC1, 0xAD
};

static
PVOID
PfxAlloc(
    _In_ SIZE_T Size)
{
    return LocalAlloc(LMEM_FIXED, Size ? Size : 1);
}

static
VOID
PfxFreeSecret(
    _In_opt_ PVOID Data,
    _In_ SIZE_T Size)
{
    if (Data)
    {
        SecureZeroMemory(Data, Size);
        LocalFree(Data);
    }
}

/* DER reading */

static
BOOL
DerReadNode(
    _In_ const BYTE *Data,
    _In_ const BYTE *End,
    _In_ ULONG Depth,
    _Out_ PDER_NODE Node)
{
    const BYTE *Cursor = Data;
    DWORD Length;
    DWORD Count;

    if (Depth > PFX_MAX_DEPTH || Cursor >= End || End - Cursor < 2)
        return FALSE;

    Node->Start = Data;
    Node->Tag = *Cursor++;
    if ((Node->Tag & 0x1F) == 0x1F)
        return FALSE;

    Length = *Cursor++;
    if (Length == 0x80)
    {
        DER_NODE Child;

        /* Indefinite length is only legal on constructed encodings */
        if (!(Node->Tag & TAG_CONSTRUCTED))
            return FALSE;

        Node->Value = Cursor;
        for (;;)
        {
            if (End - Cursor >= 2 && Cursor[0] == 0 && Cursor[1] == 0)
                break;
            if (!DerReadNode(Cursor, End, Depth + 1, &Child))
                return FALSE;
            Cursor = Child.Next;
        }
        Node->Length = (DWORD)(Cursor - Node->Value);
        Node->Next = Cursor + 2;
        return TRUE;
    }

    if (Length & 0x80)
    {
        Count = Length & 0x7F;
        if (Count == 0 || Count > 4 || (DWORD)(End - Cursor) < Count)
            return FALSE;

        Length = 0;
        while (Count)
        {
            Length = (Length << 8) | *Cursor++;
            Count -= 1;
        }
    }

    if ((DWORD)(End - Cursor) < Length)
        return FALSE;

    Node->Value = Cursor;
    Node->Length = Length;
    Node->Next = Cursor + Length;
    return TRUE;
}

static
VOID
DerOpen(
    _In_ const DER_NODE *Node,
    _In_ ULONG Depth,
    _Out_ PDER_CURSOR Cursor)
{
    Cursor->Position = Node->Value;
    Cursor->End = Node->Value + Node->Length;
    Cursor->Depth = Depth + 1;
}

static
BOOL
DerAtEnd(
    _In_ const DER_CURSOR *Cursor)
{
    return Cursor->Position >= Cursor->End;
}

/* Reads the next element; Tag 0 accepts any tag. */
static
BOOL
DerNext(
    _Inout_ PDER_CURSOR Cursor,
    _In_ BYTE Tag,
    _Out_ PDER_NODE Node)
{
    if (!DerReadNode(Cursor->Position, Cursor->End, Cursor->Depth, Node))
        return FALSE;
    if (Tag && Node->Tag != Tag)
        return FALSE;

    Cursor->Position = Node->Next;
    return TRUE;
}

static
BOOL
DerPeekTag(
    _In_ const DER_CURSOR *Cursor,
    _Out_ BYTE *Tag)
{
    if (DerAtEnd(Cursor))
        return FALSE;

    *Tag = *Cursor->Position;
    return TRUE;
}

static
PSTR
DerAppendNumber(
    _Out_writes_(Remaining) PSTR Out,
    _In_ SIZE_T Remaining,
    _In_ ULONG64 Value)
{
    CHAR Digits[24];
    SIZE_T Count = 0;

    do
    {
        Digits[Count++] = (CHAR)('0' + (Value % 10));
        Value /= 10;
    } while (Value && Count < sizeof(Digits));

    if (Count >= Remaining)
        return NULL;

    while (Count)
    {
        Count -= 1;
        *Out++ = Digits[Count];
    }
    *Out = 0;
    return Out;
}

/* Converts an OBJECT IDENTIFIER element to dotted text. */
static
BOOL
DerOidToString(
    _In_ const DER_NODE *Node,
    _Out_writes_z_(Size) PSTR Buffer,
    _In_ SIZE_T Size)
{
    PSTR Out = Buffer;
    PSTR Limit = Buffer + Size;
    ULONG64 Value = 0;
    BOOL First = TRUE;
    DWORD Index;

    if (Node->Tag != TAG_OID || !Node->Length || Size < 4)
        return FALSE;

    for (Index = 0; Index < Node->Length; Index++)
    {
        if (Value >> 57)
            return FALSE;

        Value = (Value << 7) | (Node->Value[Index] & 0x7F);
        if (Node->Value[Index] & 0x80)
            continue;

        if (First)
        {
            ULONG64 Arc = (Value < 80) ? Value / 40 : 2;

            Out = DerAppendNumber(Out, Limit - Out, Arc);
            if (!Out || Limit - Out < 2)
                return FALSE;
            *Out++ = '.';
            Value -= Arc * 40;
            First = FALSE;
        }
        else
        {
            if (Limit - Out < 2)
                return FALSE;
            *Out++ = '.';
        }

        Out = DerAppendNumber(Out, Limit - Out, Value);
        if (!Out)
            return FALSE;
        Value = 0;
    }

    /* A trailing continuation byte means a truncated arc */
    return (Node->Value[Node->Length - 1] & 0x80) == 0;
}

static
BOOL
DerOidEquals(
    _In_ const DER_NODE *Node,
    _In_ PCSTR Oid)
{
    CHAR Text[128];

    return DerOidToString(Node, Text, sizeof(Text)) && !strcmp(Text, Oid);
}

static
BOOL
DerGetUlong(
    _In_ const DER_NODE *Node,
    _Out_ DWORD *Value)
{
    const BYTE *Data = Node->Value;
    DWORD Length = Node->Length;
    DWORD Result = 0;

    if (Node->Tag != TAG_INTEGER || !Length || (Data[0] & 0x80))
        return FALSE;

    while (Length > 1 && Data[0] == 0)
    {
        Data++;
        Length -= 1;
    }
    if (Length > sizeof(Result))
        return FALSE;

    while (Length)
    {
        Result = (Result << 8) | *Data++;
        Length -= 1;
    }

    *Value = Result;
    return TRUE;
}

/* Walks a possibly constructed OCTET STRING; Out NULL only measures. */
static
BOOL
DerCollectOctets(
    _In_ const DER_NODE *Node,
    _In_ ULONG Depth,
    _Out_writes_bytes_opt_(*Size) PBYTE Out,
    _Inout_ DWORD *Size)
{
    DER_CURSOR Cursor;
    DER_NODE Child;

    if (!(Node->Tag & TAG_CONSTRUCTED))
    {
        if (Out)
            memcpy(Out + *Size, Node->Value, Node->Length);
        if (*Size + Node->Length < *Size)
            return FALSE;
        *Size += Node->Length;
        return TRUE;
    }

    DerOpen(Node, Depth, &Cursor);
    while (!DerAtEnd(&Cursor))
    {
        if (!DerNext(&Cursor, 0, &Child))
            return FALSE;
        if ((Child.Tag & ~TAG_CONSTRUCTED) != TAG_OCTET_STRING)
            return FALSE;
        if (!DerCollectOctets(&Child, Cursor.Depth, Out, Size))
            return FALSE;
    }
    return TRUE;
}

/* Returns the octets of an OCTET STRING, copying only when segmented. */
static
BOOL
DerGetOctets(
    _In_ const DER_NODE *Node,
    _In_ ULONG Depth,
    _Out_ const BYTE **Data,
    _Out_ DWORD *Size,
    _Out_ PBYTE *Allocated)
{
    DWORD Total = 0;
    PBYTE Buffer;

    *Allocated = NULL;
    if (!(Node->Tag & TAG_CONSTRUCTED))
    {
        *Data = Node->Value;
        *Size = Node->Length;
        return TRUE;
    }

    if (!DerCollectOctets(Node, Depth, NULL, &Total))
        return FALSE;

    Buffer = PfxAlloc(Total);
    if (!Buffer)
        return FALSE;

    *Size = 0;
    if (!DerCollectOctets(Node, Depth, Buffer, Size))
    {
        LocalFree(Buffer);
        return FALSE;
    }

    *Data = Buffer;
    *Allocated = Buffer;
    return TRUE;
}

/* Decodes a directory string attribute value into a new wide string. */
static
PWSTR
DerGetString(
    _In_ const DER_NODE *Node)
{
    PWSTR Text = NULL;
    DWORD Count;
    DWORD Index;
    int Needed;

    switch (Node->Tag)
    {
        case TAG_BMP_STRING:
            if (Node->Length & 1)
                return NULL;
            Count = Node->Length / 2;
            Text = PfxAlloc((Count + 1) * sizeof(WCHAR));
            if (!Text)
                return NULL;
            for (Index = 0; Index < Count; Index++)
                Text[Index] = (WCHAR)((Node->Value[2 * Index] << 8) | Node->Value[2 * Index + 1]);
            Text[Count] = 0;
            break;

        case TAG_UNIVERSAL_STRING:
            if (Node->Length & 3)
                return NULL;
            Count = Node->Length / 4;
            Text = PfxAlloc((Count + 1) * sizeof(WCHAR));
            if (!Text)
                return NULL;
            for (Index = 0; Index < Count; Index++)
                Text[Index] = (WCHAR)((Node->Value[4 * Index + 2] << 8) | Node->Value[4 * Index + 3]);
            Text[Count] = 0;
            break;

        case TAG_UTF8_STRING:
            Needed = Node->Length ?
                MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)Node->Value, Node->Length, NULL, 0) : 0;
            if (Node->Length && Needed <= 0)
                return NULL;
            Text = PfxAlloc((Needed + 1) * sizeof(WCHAR));
            if (!Text)
                return NULL;
            if (Needed)
                MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)Node->Value, Node->Length, Text, Needed);
            Text[Needed] = 0;
            break;

        case TAG_PRINTABLE_STRING:
        case TAG_T61_STRING:
        case TAG_IA5_STRING:
            Count = Node->Length;
            Text = PfxAlloc((Count + 1) * sizeof(WCHAR));
            if (!Text)
                return NULL;
            for (Index = 0; Index < Count; Index++)
                Text[Index] = Node->Value[Index];
            Text[Count] = 0;
            break;

        default:
            break;
    }

    return Text;
}

/* Hashing helpers */

static
LPCWSTR
PfxHashFromOid(
    _In_ PCSTR Oid)
{
    if (!strcmp(Oid, OID_SHA1))
        return BCRYPT_SHA1_ALGORITHM;
    if (!strcmp(Oid, OID_SHA256))
        return BCRYPT_SHA256_ALGORITHM;
    if (!strcmp(Oid, OID_SHA384))
        return BCRYPT_SHA384_ALGORITHM;
    if (!strcmp(Oid, OID_SHA512))
        return BCRYPT_SHA512_ALGORITHM;
    return NULL;
}

static
LPCWSTR
PfxHmacFromOid(
    _In_ PCSTR Oid)
{
    if (!strcmp(Oid, OID_HMAC_SHA1))
        return BCRYPT_SHA1_ALGORITHM;
    if (!strcmp(Oid, OID_HMAC_SHA256))
        return BCRYPT_SHA256_ALGORITHM;
    if (!strcmp(Oid, OID_HMAC_SHA384))
        return BCRYPT_SHA384_ALGORITHM;
    if (!strcmp(Oid, OID_HMAC_SHA512))
        return BCRYPT_SHA512_ALGORITHM;
    return NULL;
}

static
NTSTATUS
PfxHashBuffer(
    _In_ BCRYPT_ALG_HANDLE Algorithm,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ DWORD Size,
    _Out_writes_bytes_(DigestSize) PBYTE Digest,
    _In_ DWORD DigestSize)
{
    BCRYPT_HASH_HANDLE Hash;
    NTSTATUS Status;

    Status = BCryptCreateHash(Algorithm, &Hash, NULL, 0, NULL, 0, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptHashData(Hash, (PUCHAR)Data, Size, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptFinishHash(Hash, Digest, DigestSize, 0);

    BCryptDestroyHash(Hash);
    return Status;
}

/* Repeats Source to fill Target; an empty source leaves zeros. */
static
VOID
PfxRepeatFill(
    _Out_writes_bytes_(TargetSize) PBYTE Target,
    _In_ DWORD TargetSize,
    _In_reads_bytes_(SourceSize) const BYTE *Source,
    _In_ DWORD SourceSize)
{
    DWORD Offset;

    if (!SourceSize)
    {
        memset(Target, 0, TargetSize);
        return;
    }

    for (Offset = 0; Offset < TargetSize; Offset++)
        Target[Offset] = Source[Offset % SourceSize];
}

/* Key derivation from RFC 7292 appendix B; the password is UTF-16LE with its terminator. */
static
DWORD
PfxDeriveKey(
    _In_ LPCWSTR HashName,
    _In_ BYTE Purpose,
    _In_reads_bytes_opt_(PasswordBytes) PCWSTR Password,
    _In_ DWORD PasswordBytes,
    _In_reads_bytes_(SaltSize) const BYTE *Salt,
    _In_ DWORD SaltSize,
    _In_ DWORD Iterations,
    _Out_writes_bytes_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    DWORD DigestSize = 0, BlockSize = 0, Result;
    DWORD SaltPart, PasswordPart, InputSize = 0, Produced, Round, Offset, Index;
    PBYTE Buffer = NULL, PasswordBe = NULL;
    PBYTE D, I, A, B;
    ULONG Got;
    NTSTATUS Status;

    if (Password && (PasswordBytes & 1))
        return ERROR_INVALID_PASSWORD;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, HashName, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptGetProperty(Algorithm, BCRYPT_HASH_LENGTH, (PUCHAR)&DigestSize, sizeof(DigestSize), &Got, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptGetProperty(Algorithm, BCRYPT_HASH_BLOCK_LENGTH, (PUCHAR)&BlockSize, sizeof(BlockSize), &Got, 0);
    if (!NT_SUCCESS(Status))
    {
        Result = Status;
        goto Cleanup;
    }
    if (!DigestSize || DigestSize > PFX_MAX_HASH || !BlockSize || BlockSize > PFX_MAX_BLOCK)
    {
        Result = NTE_BAD_ALGID;
        goto Cleanup;
    }

    if (!Password)
        PasswordBytes = 0;
    if (SaltSize > 0x10000 || PasswordBytes > 0x10000)
    {
        Result = E_INVALIDARG;
        goto Cleanup;
    }

    SaltPart = BlockSize * ((SaltSize + BlockSize - 1) / BlockSize);
    PasswordPart = BlockSize * ((PasswordBytes + BlockSize - 1) / BlockSize);
    InputSize = SaltPart + PasswordPart;

    Buffer = PfxAlloc(BlockSize + InputSize + DigestSize + BlockSize);
    PasswordBe = PfxAlloc(PasswordBytes);
    if (!Buffer || !PasswordBe)
    {
        Result = ERROR_OUTOFMEMORY;
        goto Cleanup;
    }

    D = Buffer;
    I = D + BlockSize;
    A = I + InputSize;
    B = A + DigestSize;

    memset(D, Purpose, BlockSize);
    PfxRepeatFill(I, SaltPart, Salt, SaltSize);

    /* The KDF works on the big endian form of the password */
    for (Index = 0; Index + 1 < PasswordBytes; Index += 2)
    {
        PasswordBe[Index] = ((const BYTE *)Password)[Index + 1];
        PasswordBe[Index + 1] = ((const BYTE *)Password)[Index];
    }
    PfxRepeatFill(I + SaltPart, PasswordPart, PasswordBe, PasswordBytes);

    Produced = 0;
    while (Produced < OutputSize)
    {
        if (Iterations)
        {
            Status = PfxHashBuffer(Algorithm, D, BlockSize + InputSize, A, DigestSize);
            for (Round = 1; NT_SUCCESS(Status) && Round < Iterations; Round++)
                Status = PfxHashBuffer(Algorithm, A, DigestSize, A, DigestSize);
            if (!NT_SUCCESS(Status))
            {
                Result = Status;
                goto Cleanup;
            }
        }
        else
        {
            /* A zero count takes D || I as is */
            if (DigestSize <= BlockSize + InputSize)
            {
                memcpy(A, D, DigestSize);
            }
            else
            {
                memcpy(A, D, BlockSize + InputSize);
                memset(A + BlockSize + InputSize, 0, DigestSize - BlockSize - InputSize);
            }
        }

        if (OutputSize - Produced <= DigestSize)
        {
            memcpy(Output + Produced, A, OutputSize - Produced);
            break;
        }
        memcpy(Output + Produced, A, DigestSize);
        Produced += DigestSize;

        /* I_j = (I_j + B + 1) mod 2^(8v) for every block of I */
        PfxRepeatFill(B, BlockSize, A, DigestSize);
        for (Offset = 0; Offset < InputSize; Offset += BlockSize)
        {
            USHORT Carry = 1;

            for (Index = BlockSize; Index > 0; Index -= 1)
            {
                Carry = (USHORT)(Carry + I[Offset + Index - 1] + B[Index - 1]);
                I[Offset + Index - 1] = (BYTE)Carry;
                Carry >>= 8;
            }
        }
    }

    Result = ERROR_SUCCESS;

Cleanup:
    if (Buffer)
        PfxFreeSecret(Buffer, BlockSize + InputSize + DigestSize + BlockSize);
    if (PasswordBe)
        PfxFreeSecret(PasswordBe, PasswordBytes);
    if (Algorithm)
        BCryptCloseAlgorithmProvider(Algorithm, 0);
    return Result;
}

static
DWORD
PfxHmac(
    _In_ LPCWSTR HashName,
    _In_reads_bytes_(KeySize) const BYTE *Key,
    _In_ DWORD KeySize,
    _In_reads_bytes_(DataSize) const BYTE *Data,
    _In_ DWORD DataSize,
    _Out_writes_bytes_(MacSize) PBYTE Mac,
    _In_ DWORD MacSize)
{
    BCRYPT_ALG_HANDLE Algorithm;
    BCRYPT_HASH_HANDLE Hash;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, HashName, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptCreateHash(Algorithm, &Hash, NULL, 0, (PUCHAR)Key, KeySize, 0);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptHashData(Hash, (PUCHAR)Data, DataSize, 0);
        if (NT_SUCCESS(Status))
            Status = BCryptFinishHash(Hash, Mac, MacSize, 0);
        BCryptDestroyHash(Hash);
    }

    BCryptCloseAlgorithmProvider(Algorithm, 0);
    return NT_SUCCESS(Status) ? ERROR_SUCCESS : (DWORD)Status;
}

static
DWORD
PfxDigestSize(
    _In_ LPCWSTR HashName,
    _Out_ DWORD *Size)
{
    BCRYPT_ALG_HANDLE Algorithm;
    NTSTATUS Status;
    ULONG Got;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, HashName, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BCryptGetProperty(Algorithm, BCRYPT_HASH_LENGTH, (PUCHAR)Size, sizeof(*Size), &Got, 0);
    BCryptCloseAlgorithmProvider(Algorithm, 0);
    return NT_SUCCESS(Status) ? ERROR_SUCCESS : (DWORD)Status;
}

/* Ciphers */

typedef struct _RC2_SCHEDULE
{
    USHORT K[64];
} RC2_SCHEDULE, *PRC2_SCHEDULE;

static
VOID
Rc2ExpandKey(
    _In_reads_bytes_(KeySize) const BYTE *Key,
    _In_ DWORD KeySize,
    _In_ DWORD EffectiveBits,
    _Out_ PRC2_SCHEDULE Schedule)
{
    BYTE L[128];
    DWORD Index;
    DWORD T8;
    BYTE Mask;

    memcpy(L, Key, KeySize);
    for (Index = KeySize; Index < sizeof(L); Index++)
        L[Index] = Rc2PiTable[(BYTE)(L[Index - 1] + L[Index - KeySize])];

    T8 = (EffectiveBits + 7) / 8;
    Mask = (BYTE)(0xFF >> (8 * T8 - EffectiveBits));
    L[128 - T8] = Rc2PiTable[L[128 - T8] & Mask];

    for (Index = 128 - T8; Index > 0; Index -= 1)
        L[Index - 1] = Rc2PiTable[L[Index] ^ L[Index - 1 + T8]];

    for (Index = 0; Index < 64; Index++)
        Schedule->K[Index] = (USHORT)(L[2 * Index] | (L[2 * Index + 1] << 8));

    SecureZeroMemory(L, sizeof(L));
}

static
VOID
Rc2DecryptBlock(
    _In_ const RC2_SCHEDULE *Schedule,
    _Inout_updates_bytes_(8) PBYTE Block)
{
    static const BYTE Shift[4] = { 1, 2, 3, 5 };
    USHORT R[4];
    INT KeyIndex = 63;
    INT Round;
    INT Word;

    for (Word = 0; Word < 4; Word++)
        R[Word] = (USHORT)(Block[2 * Word] | (Block[2 * Word + 1] << 8));

    for (Round = 0; Round < 16; Round++)
    {
        if (Round == 5 || Round == 11)
        {
            for (Word = 3; Word >= 0; Word -= 1)
                R[Word] = (USHORT)(R[Word] - Schedule->K[R[(Word + 3) & 3] & 63]);
        }

        for (Word = 3; Word >= 0; Word -= 1)
        {
            USHORT Prev1 = R[(Word + 3) & 3];
            USHORT Prev2 = R[(Word + 2) & 3];
            USHORT Prev3 = R[(Word + 1) & 3];

            R[Word] = (USHORT)((R[Word] >> Shift[Word]) | (R[Word] << (16 - Shift[Word])));
            R[Word] = (USHORT)(R[Word] - Schedule->K[KeyIndex] - (Prev1 & Prev2) - ((USHORT)~Prev1 & Prev3));
            KeyIndex -= 1;
        }
    }

    for (Word = 0; Word < 4; Word++)
    {
        Block[2 * Word] = (BYTE)R[Word];
        Block[2 * Word + 1] = (BYTE)(R[Word] >> 8);
    }
}

static
VOID
Rc4Apply(
    _In_reads_bytes_(KeySize) const BYTE *Key,
    _In_ DWORD KeySize,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size)
{
    BYTE State[256];
    BYTE Swap;
    DWORD Index;
    BYTE X = 0;
    BYTE Y = 0;

    for (Index = 0; Index < 256; Index++)
        State[Index] = (BYTE)Index;

    for (Index = 0; Index < 256; Index++)
    {
        Y = (BYTE)(Y + State[Index] + Key[Index % KeySize]);
        Swap = State[Index];
        State[Index] = State[Y];
        State[Y] = Swap;
    }

    Y = 0;
    for (Index = 0; Index < Size; Index++)
    {
        X = (BYTE)(X + 1);
        Y = (BYTE)(Y + State[X]);
        Swap = State[X];
        State[X] = State[Y];
        State[Y] = Swap;
        Data[Index] ^= State[(BYTE)(State[X] + State[Y])];
    }

    SecureZeroMemory(State, sizeof(State));
}

/* Removes PKCS #7 block padding in place. */
static
BOOL
PfxStripPadding(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ DWORD Size,
    _In_ DWORD BlockSize,
    _Out_ DWORD *Plain)
{
    BYTE Pad;
    DWORD Index;

    if (!Size || Size % BlockSize)
        return FALSE;

    Pad = Data[Size - 1];
    if (!Pad || Pad > BlockSize)
        return FALSE;

    for (Index = 0; Index < Pad; Index++)
    {
        if (Data[Size - 1 - Index] != Pad)
            return FALSE;
    }

    *Plain = Size - Pad;
    return TRUE;
}

static
DWORD
PfxRc2CbcDecrypt(
    _In_reads_bytes_(KeySize) const BYTE *Key,
    _In_ DWORD KeySize,
    _In_reads_bytes_(8) const BYTE *Iv,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Out_ DWORD *Plain)
{
    RC2_SCHEDULE Schedule;
    BYTE Chain[8];
    BYTE Saved[8];
    DWORD Offset;
    DWORD Index;

    if (!Size || Size % 8)
        return NTE_BAD_DATA;

    Rc2ExpandKey(Key, KeySize, KeySize * 8, &Schedule);
    memcpy(Chain, Iv, sizeof(Chain));

    for (Offset = 0; Offset < Size; Offset += 8)
    {
        memcpy(Saved, Data + Offset, sizeof(Saved));
        Rc2DecryptBlock(&Schedule, Data + Offset);
        for (Index = 0; Index < 8; Index++)
            Data[Offset + Index] ^= Chain[Index];
        memcpy(Chain, Saved, sizeof(Chain));
    }

    SecureZeroMemory(&Schedule, sizeof(Schedule));
    return PfxStripPadding(Data, Size, 8, Plain) ? ERROR_SUCCESS : NTE_BAD_DATA;
}

static
DWORD
PfxBcryptCbcDecrypt(
    _In_ LPCWSTR AlgorithmName,
    _In_reads_bytes_(KeySize) const BYTE *Key,
    _In_ DWORD KeySize,
    _In_reads_bytes_(BlockSize) const BYTE *Iv,
    _In_ DWORD BlockSize,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Out_ DWORD *Plain)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE KeyHandle = NULL;
    BYTE Chain[16];
    ULONG Done = 0;
    NTSTATUS Status;
    DWORD Result;

    if (!Size || Size % BlockSize || BlockSize > sizeof(Chain))
        return NTE_BAD_DATA;

    Status = BCryptOpenAlgorithmProvider(&Algorithm, AlgorithmName, NULL, 0);
    if (NT_SUCCESS(Status))
    {
        Status = BCryptSetProperty(Algorithm, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                                   sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
    }
    if (NT_SUCCESS(Status))
        Status = BCryptGenerateSymmetricKey(Algorithm, &KeyHandle, NULL, 0, (PUCHAR)Key, KeySize, 0);
    if (NT_SUCCESS(Status))
    {
        memcpy(Chain, Iv, BlockSize);
        Status = BCryptDecrypt(KeyHandle, Data, Size, NULL, Chain, BlockSize, Data, Size, &Done, 0);
    }

    if (!NT_SUCCESS(Status))
        Result = Status;
    else if (!PfxStripPadding(Data, Done, BlockSize, Plain))
        Result = NTE_BAD_DATA;
    else
        Result = ERROR_SUCCESS;

    if (KeyHandle)
        BCryptDestroyKey(KeyHandle);
    if (Algorithm)
        BCryptCloseAlgorithmProvider(Algorithm, 0);
    return Result;
}

/* Legacy PKCS #12 PBE schemes, all keyed through SHA-1. */
static
DWORD
PfxDecryptPkcs12Pbe(
    _In_ DWORD Scheme,
    _In_ const DER_NODE *Params,
    _In_ ULONG Depth,
    _In_reads_bytes_opt_(PasswordBytes) PCWSTR Password,
    _In_ DWORD PasswordBytes,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Out_ DWORD *Plain)
{
    DER_CURSOR Cursor;
    DER_NODE Salt, Count;
    DWORD Iterations;
    DWORD KeySize;
    BYTE Key[24];
    BYTE Iv[8];
    DWORD Result;

    if (Params->Tag != TAG_SEQUENCE)
        return CRYPT_E_BAD_ENCODE;

    DerOpen(Params, Depth, &Cursor);
    if (!DerNext(&Cursor, TAG_OCTET_STRING, &Salt) ||
        !DerNext(&Cursor, TAG_INTEGER, &Count) ||
        !DerGetUlong(&Count, &Iterations))
    {
        return CRYPT_E_BAD_ENCODE;
    }
    if (Iterations < 1 || Iterations > PFX_MAX_ITERATIONS)
        return E_INVALIDARG;

    switch (Scheme)
    {
        case 1: KeySize = 16; break;
        case 2: KeySize = 5; break;
        case 3: KeySize = 24; break;
        case 4: KeySize = 16; break;
        case 5: KeySize = 16; break;
        case 6: KeySize = 5; break;
        default: return NTE_BAD_ALGID;
    }

    Result = PfxDeriveKey(BCRYPT_SHA1_ALGORITHM, KDF_ID_KEY, Password, PasswordBytes,
                          Salt.Value, Salt.Length, Iterations, Key, KeySize);
    if (Result == ERROR_SUCCESS && Scheme > 2)
    {
        Result = PfxDeriveKey(BCRYPT_SHA1_ALGORITHM, KDF_ID_IV, Password, PasswordBytes,
                              Salt.Value, Salt.Length, Iterations, Iv, sizeof(Iv));
    }
    if (Result != ERROR_SUCCESS)
        goto Cleanup;

    switch (Scheme)
    {
        case 1:
        case 2:
            Rc4Apply(Key, KeySize, Data, Size);
            *Plain = Size;
            break;

        case 4:
            /* Two key triple DES runs as K1 K2 K1 */
            memcpy(Key + 16, Key, 8);
            KeySize = 24;
            /* fall through */
        case 3:
            Result = PfxBcryptCbcDecrypt(BCRYPT_3DES_ALGORITHM, Key, KeySize, Iv, 8, Data, Size, Plain);
            break;

        default:
            Result = PfxRc2CbcDecrypt(Key, KeySize, Iv, Data, Size, Plain);
            break;
    }

Cleanup:
    SecureZeroMemory(Key, sizeof(Key));
    SecureZeroMemory(Iv, sizeof(Iv));
    return Result;
}

/* PBES2 with PBKDF2 and AES, the only PBES2 ciphers Windows accepts. */
static
DWORD
PfxDecryptPbes2(
    _In_ const DER_NODE *Params,
    _In_ ULONG Depth,
    _In_reads_bytes_opt_(PasswordBytes) PCWSTR Password,
    _In_ DWORD PasswordBytes,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Out_ DWORD *Plain)
{
    DER_CURSOR Outer, Kdf, KdfParams, Scheme, Prf;
    DER_NODE KdfSeq, KdfOid, KdfParamSeq, Salt, Count, Optional, PrfOid;
    DER_NODE SchemeSeq, SchemeOid, Iv;
    CHAR Text[64];
    LPCWSTR PrfHash = BCRYPT_SHA1_ALGORITHM;
    BCRYPT_ALG_HANDLE Hmac = NULL;
    DWORD Iterations, KeySize, Result;
    BYTE Key[32];
    PSTR Utf8 = NULL;
    int Utf8Size = 0;
    PBYTE Copy = NULL;
    BOOL TryUtf8;
    NTSTATUS Status;

    if (Params->Tag != TAG_SEQUENCE)
        return CRYPT_E_BAD_ENCODE;

    DerOpen(Params, Depth, &Outer);
    if (!DerNext(&Outer, TAG_SEQUENCE, &KdfSeq) || !DerNext(&Outer, TAG_SEQUENCE, &SchemeSeq))
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&KdfSeq, Outer.Depth, &Kdf);
    if (!DerNext(&Kdf, TAG_OID, &KdfOid) || !DerOidEquals(&KdfOid, szOID_PKCS_5_PBKDF2))
        return E_INVALIDARG;
    if (!DerNext(&Kdf, TAG_SEQUENCE, &KdfParamSeq))
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&KdfParamSeq, Kdf.Depth, &KdfParams);
    if (!DerNext(&KdfParams, TAG_OCTET_STRING, &Salt) ||
        !DerNext(&KdfParams, TAG_INTEGER, &Count) ||
        !DerGetUlong(&Count, &Iterations))
    {
        return CRYPT_E_BAD_ENCODE;
    }
    if (Iterations < 1 || Iterations > PFX_MAX_ITERATIONS)
        return E_INVALIDARG;

    while (!DerAtEnd(&KdfParams))
    {
        if (!DerNext(&KdfParams, 0, &Optional))
            return CRYPT_E_BAD_ENCODE;
        if (Optional.Tag != TAG_SEQUENCE)
            continue;

        DerOpen(&Optional, KdfParams.Depth, &Prf);
        if (!DerNext(&Prf, TAG_OID, &PrfOid) || !DerOidToString(&PrfOid, Text, sizeof(Text)))
            return CRYPT_E_BAD_ENCODE;
        PrfHash = PfxHmacFromOid(Text);
        if (!PrfHash)
            return E_INVALIDARG;
    }

    DerOpen(&SchemeSeq, Outer.Depth, &Scheme);
    if (!DerNext(&Scheme, TAG_OID, &SchemeOid) || !DerOidToString(&SchemeOid, Text, sizeof(Text)))
        return CRYPT_E_BAD_ENCODE;

    if (!strcmp(Text, OID_AES128_CBC))
        KeySize = 16;
    else if (!strcmp(Text, OID_AES192_CBC))
        KeySize = 24;
    else if (!strcmp(Text, OID_AES256_CBC))
        KeySize = 32;
    else
        return E_INVALIDARG;

    if (!DerNext(&Scheme, TAG_OCTET_STRING, &Iv) || Iv.Length != 16)
        return CRYPT_E_BAD_ENCODE;

    Status = BCryptOpenAlgorithmProvider(&Hmac, PrfHash, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!NT_SUCCESS(Status))
        return Status;

    /* First the UTF-8 form of the password, then the raw UTF-16 bytes */
    if (Password)
    {
        Utf8Size = WideCharToMultiByte(CP_UTF8, 0, Password, -1, NULL, 0, NULL, NULL);
        if (Utf8Size > 0)
        {
            Utf8 = PfxAlloc(Utf8Size);
            if (Utf8 && !WideCharToMultiByte(CP_UTF8, 0, Password, -1, Utf8, Utf8Size, NULL, NULL))
            {
                LocalFree(Utf8);
                Utf8 = NULL;
            }
        }
    }
    TryUtf8 = (Utf8 != NULL);

    Copy = PfxAlloc(Size);
    if (!Copy)
    {
        Result = ERROR_OUTOFMEMORY;
        goto Cleanup;
    }

    for (;;)
    {
        const BYTE *Secret = TryUtf8 ? (const BYTE *)Utf8 : (const BYTE *)Password;
        DWORD SecretSize = TryUtf8 ? (DWORD)strlen(Utf8) : (Password ? PasswordBytes : 0);

        Status = BCryptDeriveKeyPBKDF2(Hmac, (PUCHAR)Secret, SecretSize, (PUCHAR)Salt.Value, Salt.Length,
                                       Iterations, Key, KeySize, 0);
        if (!NT_SUCCESS(Status))
        {
            Result = Status;
            break;
        }

        memcpy(Copy, Data, Size);
        Result = PfxBcryptCbcDecrypt(BCRYPT_AES_ALGORITHM, Key, KeySize, Iv.Value, 16, Copy, Size, Plain);
        if (Result == ERROR_SUCCESS)
        {
            memcpy(Data, Copy, *Plain);
            break;
        }
        if (!TryUtf8)
            break;
        TryUtf8 = FALSE;
    }

Cleanup:
    SecureZeroMemory(Key, sizeof(Key));
    if (Copy)
        PfxFreeSecret(Copy, Size);
    if (Utf8)
        PfxFreeSecret(Utf8, Utf8Size);
    BCryptCloseAlgorithmProvider(Hmac, 0);
    return Result;
}

/* Decrypts in place with the scheme named by an AlgorithmIdentifier element. */
static
DWORD
PfxDecrypt(
    _In_ const DER_NODE *AlgorithmId,
    _In_ ULONG Depth,
    _In_ PPFX_PARSE_STATE State,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Out_ DWORD *Plain)
{
    DER_CURSOR Cursor;
    DER_NODE Oid, Params;
    CHAR Text[64];
    SIZE_T PrefixSize = sizeof(OID_PBE_PREFIX) - 1;

    if (AlgorithmId->Tag != TAG_SEQUENCE)
        return CRYPT_E_BAD_ENCODE;

    DerOpen(AlgorithmId, Depth, &Cursor);
    if (!DerNext(&Cursor, TAG_OID, &Oid) || !DerOidToString(&Oid, Text, sizeof(Text)))
        return CRYPT_E_BAD_ENCODE;
    if (!DerNext(&Cursor, 0, &Params))
        return CRYPT_E_BAD_ENCODE;

    if (!strncmp(Text, OID_PBE_PREFIX, PrefixSize) && Text[PrefixSize] && !Text[PrefixSize + 1])
    {
        return PfxDecryptPkcs12Pbe(Text[PrefixSize] - '0', &Params, Cursor.Depth, State->Password,
                                   State->PasswordBytes, Data, Size, Plain);
    }

    if (!strcmp(Text, szOID_PKCS_5_PBES2))
    {
        return PfxDecryptPbes2(&Params, Cursor.Depth, State->Password, State->PasswordBytes,
                               Data, Size, Plain);
    }

    return NTE_BAD_ALGID;
}

/* Result building */

static
VOID
PfxFreeAttributes(
    _Inout_ PPFX_BAG_ATTRIBUTES Attributes)
{
    if (Attributes->FriendlyName)
        LocalFree(Attributes->FriendlyName);
    if (Attributes->ProviderName)
        LocalFree(Attributes->ProviderName);
    if (Attributes->LocalKeyId.pbData)
        LocalFree(Attributes->LocalKeyId.pbData);
    ZeroMemory(Attributes, sizeof(*Attributes));
}

static
DWORD
PfxParseAttributes(
    _In_ const DER_NODE *Set,
    _In_ ULONG Depth,
    _Out_ PPFX_BAG_ATTRIBUTES Attributes)
{
    DER_CURSOR List, Attribute, Values;
    DER_NODE Entry, Oid, ValueSet, Value;
    CHAR Text[64];

    ZeroMemory(Attributes, sizeof(*Attributes));

    DerOpen(Set, Depth, &List);
    while (!DerAtEnd(&List))
    {
        if (!DerNext(&List, TAG_SEQUENCE, &Entry))
            return CRYPT_E_BAD_ENCODE;

        DerOpen(&Entry, List.Depth, &Attribute);
        if (!DerNext(&Attribute, TAG_OID, &Oid) || !DerOidToString(&Oid, Text, sizeof(Text)) ||
            !DerNext(&Attribute, TAG_SET, &ValueSet))
        {
            return CRYPT_E_BAD_ENCODE;
        }

        DerOpen(&ValueSet, Attribute.Depth, &Values);
        if (DerAtEnd(&Values))
            continue;
        if (!DerNext(&Values, 0, &Value))
            return CRYPT_E_BAD_ENCODE;

        if (!strcmp(Text, szOID_PKCS_12_FRIENDLY_NAME_ATTR))
        {
            if (!Attributes->FriendlyName)
                Attributes->FriendlyName = DerGetString(&Value);
        }
        else if (!strcmp(Text, szOID_PKCS_12_KEY_PROVIDER_NAME_ATTR))
        {
            if (!Attributes->ProviderName)
                Attributes->ProviderName = DerGetString(&Value);
        }
        else if (!strcmp(Text, szOID_PKCS_12_LOCAL_KEY_ID))
        {
            if (!Attributes->LocalKeyId.pbData && Value.Tag == TAG_OCTET_STRING)
            {
                Attributes->LocalKeyId.pbData = PfxAlloc(Value.Length);
                if (!Attributes->LocalKeyId.pbData)
                    return ERROR_OUTOFMEMORY;
                memcpy(Attributes->LocalKeyId.pbData, Value.Value, Value.Length);
                Attributes->LocalKeyId.cbData = Value.Length;
            }
        }
        else if (!strcmp(Text, szOID_LOCAL_MACHINE_KEYSET))
        {
            Attributes->MachineKeySet = TRUE;
        }
    }

    return ERROR_SUCCESS;
}

static
BOOL
PfxGrow(
    _Inout_ PVOID *Array,
    _In_ ULONG Count,
    _In_ SIZE_T ElementSize)
{
    PVOID Bigger;

    if (Count >= 0x100000)
        return FALSE;

    Bigger = PfxAlloc((Count + 1) * ElementSize);
    if (!Bigger)
        return FALSE;

    if (*Array)
    {
        memcpy(Bigger, *Array, Count * ElementSize);
        LocalFree(*Array);
    }
    *Array = Bigger;
    return TRUE;
}

static
DWORD
PfxAddCert(
    _In_ PPFX_PARSE_STATE State,
    _In_ const DER_NODE *Bag,
    _In_ ULONG Depth,
    _Inout_ PPFX_BAG_ATTRIBUTES Attributes)
{
    PPFX_CONTENTS Contents = State->Contents;
    DER_CURSOR Cursor, Wrapper;
    DER_NODE Oid, Explicit, Value;
    const BYTE *Data;
    DWORD Size;
    PBYTE Segmented;
    PPFX_CERT_ENTRY Entry;

    if (Bag->Tag != TAG_SEQUENCE)
        return CRYPT_E_BAD_ENCODE;

    DerOpen(Bag, Depth, &Cursor);
    if (!DerNext(&Cursor, TAG_OID, &Oid) || !DerNext(&Cursor, TAG_CONTEXT_0, &Explicit))
        return CRYPT_E_BAD_ENCODE;

    /* SDSI certificates have no store representation */
    if (!DerOidEquals(&Oid, OID_CERT_X509))
        return ERROR_SUCCESS;

    DerOpen(&Explicit, Cursor.Depth, &Wrapper);
    if (!DerNext(&Wrapper, 0, &Value) || (Value.Tag & ~TAG_CONSTRUCTED) != TAG_OCTET_STRING)
        return CRYPT_E_BAD_ENCODE;
    if (!DerGetOctets(&Value, Wrapper.Depth, &Data, &Size, &Segmented))
        return CRYPT_E_BAD_ENCODE;

    if (!PfxGrow((PVOID *)&Contents->Certs, Contents->CertCount, sizeof(*Contents->Certs)))
    {
        if (Segmented)
            LocalFree(Segmented);
        return ERROR_OUTOFMEMORY;
    }

    Entry = &Contents->Certs[Contents->CertCount];
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->Encoded.pbData = Segmented;
    if (!Segmented)
    {
        Entry->Encoded.pbData = PfxAlloc(Size);
        if (!Entry->Encoded.pbData)
            return ERROR_OUTOFMEMORY;
        memcpy(Entry->Encoded.pbData, Data, Size);
    }
    Entry->Encoded.cbData = Size;
    Entry->Attributes = *Attributes;
    ZeroMemory(Attributes, sizeof(*Attributes));
    Contents->CertCount += 1;
    return ERROR_SUCCESS;
}

static
DWORD
PfxAddKey(
    _In_ PPFX_PARSE_STATE State,
    _In_ const DER_NODE *Bag,
    _In_ ULONG Depth,
    _In_ BOOL Shrouded,
    _Inout_ PPFX_BAG_ATTRIBUTES Attributes)
{
    PPFX_CONTENTS Contents = State->Contents;
    DER_CURSOR Cursor;
    DER_NODE Algorithm, Encrypted;
    const BYTE *Data;
    DWORD Size, Plain;
    PBYTE Segmented = NULL, Key;
    PPFX_KEY_ENTRY Entry;
    DWORD Result;

    if (Bag->Tag != TAG_SEQUENCE)
        return CRYPT_E_BAD_ENCODE;

    if (!Shrouded)
    {
        /* The bag value is the PrivateKeyInfo element itself */
        Plain = (DWORD)(Bag->Next - Bag->Start);
        Key = PfxAlloc(Plain);
        if (!Key)
            return ERROR_OUTOFMEMORY;
        memcpy(Key, Bag->Start, Plain);
    }
    else
    {
        DerOpen(Bag, Depth, &Cursor);
        if (!DerNext(&Cursor, TAG_SEQUENCE, &Algorithm) || !DerNext(&Cursor, 0, &Encrypted) ||
            (Encrypted.Tag & ~TAG_CONSTRUCTED) != TAG_OCTET_STRING)
        {
            return CRYPT_E_BAD_ENCODE;
        }
        if (!DerGetOctets(&Encrypted, Cursor.Depth, &Data, &Size, &Segmented))
            return CRYPT_E_BAD_ENCODE;

        Key = Segmented;
        if (!Key)
        {
            Key = PfxAlloc(Size);
            if (!Key)
                return ERROR_OUTOFMEMORY;
            memcpy(Key, Data, Size);
        }

        Result = PfxDecrypt(&Algorithm, Cursor.Depth, State, Key, Size, &Plain);
        if (Result != ERROR_SUCCESS)
        {
            PfxFreeSecret(Key, Size);
            return Result;
        }
    }

    if (!PfxGrow((PVOID *)&Contents->Keys, Contents->KeyCount, sizeof(*Contents->Keys)))
    {
        PfxFreeSecret(Key, Plain);
        return ERROR_OUTOFMEMORY;
    }

    Entry = &Contents->Keys[Contents->KeyCount];
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->PrivateKeyInfo.pbData = Key;
    Entry->PrivateKeyInfo.cbData = Plain;
    Entry->Attributes = *Attributes;
    ZeroMemory(Attributes, sizeof(*Attributes));
    Contents->KeyCount += 1;
    return ERROR_SUCCESS;
}

static
DWORD
PfxReadSafeContents(
    _In_ PPFX_PARSE_STATE State,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ DWORD Size,
    _In_ ULONG Depth)
{
    DER_NODE List, Bag, Oid, Explicit, Value, Tail;
    DER_CURSOR Bags, Fields, Wrapper;
    PFX_BAG_ATTRIBUTES Attributes;
    CHAR Text[64];
    DWORD Result;

    if (!DerReadNode(Data, Data + Size, Depth, &List) || List.Tag != TAG_SEQUENCE)
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&List, Depth, &Bags);
    while (!DerAtEnd(&Bags))
    {
        if (!DerNext(&Bags, TAG_SEQUENCE, &Bag))
            return CRYPT_E_BAD_ENCODE;

        DerOpen(&Bag, Bags.Depth, &Fields);
        if (!DerNext(&Fields, TAG_OID, &Oid) || !DerOidToString(&Oid, Text, sizeof(Text)) ||
            !DerNext(&Fields, TAG_CONTEXT_0, &Explicit))
        {
            return CRYPT_E_BAD_ENCODE;
        }

        DerOpen(&Explicit, Fields.Depth, &Wrapper);
        if (!DerNext(&Wrapper, 0, &Value))
            return CRYPT_E_BAD_ENCODE;

        ZeroMemory(&Attributes, sizeof(Attributes));
        if (!DerAtEnd(&Fields))
        {
            if (!DerNext(&Fields, TAG_SET, &Tail))
                return CRYPT_E_BAD_ENCODE;
            Result = PfxParseAttributes(&Tail, Fields.Depth, &Attributes);
            if (Result != ERROR_SUCCESS)
            {
                PfxFreeAttributes(&Attributes);
                return Result;
            }
        }

        if (!strcmp(Text, OID_BAG_CERT))
        {
            Result = PfxAddCert(State, &Value, Wrapper.Depth, &Attributes);
        }
        else if (!strcmp(Text, OID_BAG_KEY) || !strcmp(Text, OID_BAG_SHROUDED_KEY))
        {
            if (State->Flags & PFX_PARSE_SKIP_KEYS)
                Result = ERROR_SUCCESS;
            else
                Result = PfxAddKey(State, &Value, Wrapper.Depth, !strcmp(Text, OID_BAG_SHROUDED_KEY), &Attributes);
        }
        else if (!strcmp(Text, OID_BAG_SAFE_CONTENTS))
        {
            Result = PfxReadSafeContents(State, Value.Start, (DWORD)(Value.Next - Value.Start), Wrapper.Depth);
        }
        else
        {
            /* CRL, secret and unknown bags carry nothing to import */
            Result = ERROR_SUCCESS;
        }

        PfxFreeAttributes(&Attributes);
        if (Result != ERROR_SUCCESS)
            return Result;
    }

    return ERROR_SUCCESS;
}

/* Handles one ContentInfo of the AuthenticatedSafe. */
static
DWORD
PfxReadContentInfo(
    _In_ PPFX_PARSE_STATE State,
    _In_ const DER_NODE *Info,
    _In_ ULONG Depth)
{
    DER_CURSOR Cursor, Wrapper, Encrypted, Inner;
    DER_NODE Oid, Explicit, Octets, Sequence, Version, InnerInfo, InnerOid, Algorithm, Payload;
    const BYTE *Data;
    DWORD Size, Plain, Number, Result;
    PBYTE Segmented, Copy;

    DerOpen(Info, Depth, &Cursor);
    if (!DerNext(&Cursor, TAG_OID, &Oid) || !DerNext(&Cursor, TAG_CONTEXT_0, &Explicit))
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&Explicit, Cursor.Depth, &Wrapper);

    if (DerOidEquals(&Oid, OID_PKCS7_DATA))
    {
        if (!DerNext(&Wrapper, 0, &Octets) || (Octets.Tag & ~TAG_CONSTRUCTED) != TAG_OCTET_STRING)
            return CRYPT_E_BAD_ENCODE;
        if (!DerGetOctets(&Octets, Wrapper.Depth, &Data, &Size, &Segmented))
            return CRYPT_E_BAD_ENCODE;

        Result = PfxReadSafeContents(State, Data, Size, Wrapper.Depth);
        if (Segmented)
            LocalFree(Segmented);
        return Result;
    }

    if (!DerOidEquals(&Oid, OID_PKCS7_ENCRYPTED))
        return CRYPT_E_BAD_ENCODE;

    if (State->Flags & PFX_PARSE_PLAIN_ONLY)
        return ERROR_SUCCESS;

    /* EncryptedData ::= SEQUENCE { version, EncryptedContentInfo } */
    if (!DerNext(&Wrapper, TAG_SEQUENCE, &Sequence))
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&Sequence, Wrapper.Depth, &Encrypted);
    if (!DerNext(&Encrypted, TAG_INTEGER, &Version) || !DerGetUlong(&Version, &Number) || Number != 0 ||
        !DerNext(&Encrypted, TAG_SEQUENCE, &InnerInfo))
    {
        return CRYPT_E_BAD_ENCODE;
    }

    DerOpen(&InnerInfo, Encrypted.Depth, &Inner);
    if (!DerNext(&Inner, TAG_OID, &InnerOid) || !DerOidEquals(&InnerOid, OID_PKCS7_DATA) ||
        !DerNext(&Inner, TAG_SEQUENCE, &Algorithm) || !DerNext(&Inner, 0, &Payload) ||
        (Payload.Tag != TAG_CONTEXT_0_PRIM && Payload.Tag != TAG_CONTEXT_0))
    {
        return CRYPT_E_BAD_ENCODE;
    }
    if (!DerGetOctets(&Payload, Inner.Depth, &Data, &Size, &Segmented))
        return CRYPT_E_BAD_ENCODE;

    Copy = Segmented;
    if (!Copy)
    {
        Copy = PfxAlloc(Size);
        if (!Copy)
            return ERROR_OUTOFMEMORY;
        memcpy(Copy, Data, Size);
    }

    Result = PfxDecrypt(&Algorithm, Inner.Depth, State, Copy, Size, &Plain);
    if (Result != ERROR_SUCCESS)
        Result = NTE_FAIL;
    else
        Result = PfxReadSafeContents(State, Copy, Plain, Inner.Depth);

    PfxFreeSecret(Copy, Size);
    return Result;
}

static
DWORD
PfxVerifyMac(
    _In_ PPFX_PARSE_STATE State,
    _In_ const DER_NODE *MacData,
    _In_ ULONG Depth,
    _In_reads_bytes_(Size) const BYTE *Content,
    _In_ DWORD Size)
{
    DER_CURSOR Cursor, Digest, Algorithm;
    DER_NODE DigestInfo, AlgorithmId, Oid, Expected, Salt, Count;
    CHAR Text[64];
    LPCWSTR HashName;
    DWORD Iterations = 1, DigestSize, Result;
    BYTE Key[PFX_MAX_HASH];
    BYTE Mac[PFX_MAX_HASH];

    DerOpen(MacData, Depth, &Cursor);
    if (!DerNext(&Cursor, TAG_SEQUENCE, &DigestInfo) || !DerNext(&Cursor, TAG_OCTET_STRING, &Salt))
        return CRYPT_E_BAD_ENCODE;
    if (!DerAtEnd(&Cursor))
    {
        if (!DerNext(&Cursor, TAG_INTEGER, &Count) || !DerGetUlong(&Count, &Iterations))
            return CRYPT_E_BAD_ENCODE;
    }
    if (Iterations < 1 || Iterations > PFX_MAX_ITERATIONS)
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&DigestInfo, Cursor.Depth, &Digest);
    if (!DerNext(&Digest, TAG_SEQUENCE, &AlgorithmId) || !DerNext(&Digest, TAG_OCTET_STRING, &Expected))
        return CRYPT_E_BAD_ENCODE;

    DerOpen(&AlgorithmId, Digest.Depth, &Algorithm);
    if (!DerNext(&Algorithm, TAG_OID, &Oid) || !DerOidToString(&Oid, Text, sizeof(Text)))
        return CRYPT_E_BAD_ENCODE;

    HashName = PfxHashFromOid(Text);
    if (!HashName)
        return NTE_BAD_ALGID;

    Result = PfxDigestSize(HashName, &DigestSize);
    if (Result != ERROR_SUCCESS)
        return Result;
    if (!DigestSize || DigestSize > PFX_MAX_HASH)
        return NTE_BAD_ALGID;

    Result = PfxDeriveKey(HashName, KDF_ID_MAC, State->Password, State->PasswordBytes,
                          Salt.Value, Salt.Length, Iterations, Key, DigestSize);
    if (Result == ERROR_SUCCESS)
        Result = PfxHmac(HashName, Key, DigestSize, Content, Size, Mac, DigestSize);

    SecureZeroMemory(Key, sizeof(Key));
    if (Result != ERROR_SUCCESS)
        return Result;

    if (Expected.Length != DigestSize || memcmp(Expected.Value, Mac, DigestSize))
        return ERROR_INVALID_PASSWORD;

    return ERROR_SUCCESS;
}

VOID
Pkcs12FreeContents(
    _Inout_ PPFX_CONTENTS Contents)
{
    ULONG Index;

    for (Index = 0; Index < Contents->CertCount; Index++)
    {
        LocalFree(Contents->Certs[Index].Encoded.pbData);
        PfxFreeAttributes(&Contents->Certs[Index].Attributes);
    }
    for (Index = 0; Index < Contents->KeyCount; Index++)
    {
        PfxFreeSecret(Contents->Keys[Index].PrivateKeyInfo.pbData, Contents->Keys[Index].PrivateKeyInfo.cbData);
        PfxFreeAttributes(&Contents->Keys[Index].Attributes);
    }
    if (Contents->Certs)
        LocalFree(Contents->Certs);
    if (Contents->Keys)
        LocalFree(Contents->Keys);
    ZeroMemory(Contents, sizeof(*Contents));
}

/* Reads PFX ::= SEQUENCE { version, authSafe ContentInfo, macData OPTIONAL }. */
static
BOOL
PfxReadOuter(
    _In_ const CRYPT_DATA_BLOB *Pfx,
    _Out_ PDER_NODE AuthSafe,
    _Out_ PDER_NODE MacData,
    _Out_ BOOL *HasMac)
{
    DER_NODE Root, Version;
    DER_CURSOR Cursor;
    DWORD Number;

    *HasMac = FALSE;
    if (!Pfx || !Pfx->pbData || !DerReadNode(Pfx->pbData, Pfx->pbData + Pfx->cbData, 0, &Root) ||
        Root.Tag != TAG_SEQUENCE)
    {
        return FALSE;
    }

    DerOpen(&Root, 0, &Cursor);
    if (!DerNext(&Cursor, TAG_INTEGER, &Version) || !DerGetUlong(&Version, &Number) || Number != 3 ||
        !DerNext(&Cursor, TAG_SEQUENCE, AuthSafe))
    {
        return FALSE;
    }

    if (!DerAtEnd(&Cursor))
    {
        if (!DerNext(&Cursor, TAG_SEQUENCE, MacData))
            return FALSE;
        *HasMac = TRUE;
    }
    return TRUE;
}

BOOL
Pkcs12ReadPrivateKeyInfo(
    _In_ const CRYPT_DATA_BLOB *PrivateKeyInfo,
    _Out_writes_z_(OidSize) PSTR Oid,
    _In_ SIZE_T OidSize,
    _Out_ PCRYPT_DATA_BLOB PrivateKey)
{
    DER_NODE Root, Version, Algorithm, AlgorithmOid, Key;
    DER_CURSOR Cursor, Inner;

    ZeroMemory(PrivateKey, sizeof(*PrivateKey));
    if (!DerReadNode(PrivateKeyInfo->pbData, PrivateKeyInfo->pbData + PrivateKeyInfo->cbData, 0, &Root) ||
        Root.Tag != TAG_SEQUENCE)
    {
        return FALSE;
    }

    DerOpen(&Root, 0, &Cursor);
    if (!DerNext(&Cursor, TAG_INTEGER, &Version) || !DerNext(&Cursor, TAG_SEQUENCE, &Algorithm) ||
        !DerNext(&Cursor, TAG_OCTET_STRING, &Key))
    {
        return FALSE;
    }

    DerOpen(&Algorithm, Cursor.Depth, &Inner);
    if (!DerNext(&Inner, TAG_OID, &AlgorithmOid) || !DerOidToString(&AlgorithmOid, Oid, OidSize))
        return FALSE;

    PrivateKey->pbData = (PBYTE)Key.Value;
    PrivateKey->cbData = Key.Length;
    return TRUE;
}

BOOL
Pkcs12LooksLikePfx(
    _In_ const CRYPT_DATA_BLOB *Pfx)
{
    DER_NODE AuthSafe, MacData;
    BOOL HasMac;

    return PfxReadOuter(Pfx, &AuthSafe, &MacData, &HasMac);
}

DWORD
Pkcs12Parse(
    _In_ const CRYPT_DATA_BLOB *Pfx,
    _In_reads_bytes_opt_(PasswordBytes) PCWSTR Password,
    _In_ DWORD PasswordBytes,
    _In_ DWORD Flags,
    _Out_ PPFX_CONTENTS Contents)
{
    PFX_PARSE_STATE State;
    DER_NODE AuthSafe, MacData, Oid, Explicit, Octets, List, Info;
    DER_CURSOR Cursor, Wrapper, Infos;
    const BYTE *Data;
    DWORD Size, Result;
    PBYTE Segmented = NULL;
    BOOL HasMac;

    ZeroMemory(Contents, sizeof(*Contents));

    if (!PfxReadOuter(Pfx, &AuthSafe, &MacData, &HasMac))
        return CRYPT_E_BAD_ENCODE;

    /* Only password integrity mode with a data authSafe is supported */
    DerOpen(&AuthSafe, 1, &Cursor);
    if (!DerNext(&Cursor, TAG_OID, &Oid) || !DerOidEquals(&Oid, OID_PKCS7_DATA) ||
        !DerNext(&Cursor, TAG_CONTEXT_0, &Explicit))
    {
        return CRYPT_E_BAD_ENCODE;
    }

    DerOpen(&Explicit, Cursor.Depth, &Wrapper);
    if (!DerNext(&Wrapper, 0, &Octets) || (Octets.Tag & ~TAG_CONSTRUCTED) != TAG_OCTET_STRING)
        return CRYPT_E_BAD_ENCODE;
    if (!DerGetOctets(&Octets, Wrapper.Depth, &Data, &Size, &Segmented))
        return CRYPT_E_BAD_ENCODE;

    State.Password = Password;
    State.PasswordBytes = Password ? PasswordBytes : 0;
    State.Flags = Flags;
    State.Contents = Contents;

    if (HasMac && !(Flags & PFX_PARSE_PLAIN_ONLY))
    {
        Result = PfxVerifyMac(&State, &MacData, 1, Data, Size);
        if (Result != ERROR_SUCCESS)
            goto Cleanup;
    }

    if (!DerReadNode(Data, Data + Size, Wrapper.Depth, &List) || List.Tag != TAG_SEQUENCE)
    {
        Result = CRYPT_E_BAD_ENCODE;
        goto Cleanup;
    }

    Result = ERROR_SUCCESS;
    DerOpen(&List, Wrapper.Depth, &Infos);
    while (!DerAtEnd(&Infos))
    {
        if (!DerNext(&Infos, TAG_SEQUENCE, &Info))
        {
            Result = CRYPT_E_BAD_ENCODE;
            break;
        }

        Result = PfxReadContentInfo(&State, &Info, Infos.Depth);
        if (Result != ERROR_SUCCESS)
            break;
    }

Cleanup:
    if (Segmented)
        LocalFree(Segmented);
    if (Result != ERROR_SUCCESS)
        Pkcs12FreeContents(Contents);
    return Result;
}
