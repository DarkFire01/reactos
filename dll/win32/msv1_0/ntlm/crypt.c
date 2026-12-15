/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM hashing and RC4 helpers
 */

#include "../precomp.h"

/* ntdll exports the MD4 and MD5 primitives with this context layout */
VOID NTAPI MD5Init(PNTLM_MD5 Context);
VOID NTAPI MD5Update(PNTLM_MD5 Context, const UCHAR *Data, ULONG Length);
VOID NTAPI MD5Final(PNTLM_MD5 Context);
VOID NTAPI MD4Init(PNTLM_MD5 Context);
VOID NTAPI MD4Update(PNTLM_MD5 Context, const UCHAR *Data, ULONG Length);
VOID NTAPI MD4Final(PNTLM_MD5 Context);

BOOLEAN WINAPI SystemFunction036(PVOID Buffer, ULONG Length);


VOID
NtlmMd5Init(
    _Out_ PNTLM_MD5 Md5)
{
    MD5Init(Md5);
}


VOID
NtlmMd5Update(
    _Inout_ PNTLM_MD5 Md5,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (Length != 0)
        MD5Update(Md5, Data, Length);
}


VOID
NtlmMd5Final(
    _Inout_ PNTLM_MD5 Md5,
    _Out_writes_bytes_(16) PUCHAR Digest)
{
    MD5Final(Md5);
    RtlCopyMemory(Digest, Md5->Digest, 16);
    RtlSecureZeroMemory(Md5, sizeof(*Md5));
}


VOID
NtlmMd4(
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(16) PUCHAR Digest)
{
    NTLM_MD5 Md4;

    MD4Init(&Md4);
    if (Length != 0)
        MD4Update(&Md4, Data, Length);
    MD4Final(&Md4);

    RtlCopyMemory(Digest, Md4.Digest, 16);
    RtlSecureZeroMemory(&Md4, sizeof(Md4));
}


VOID
NtlmHmacMd5Init(
    _Out_ PNTLM_HMAC_MD5 Hmac,
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength)
{
    UCHAR KeyBlock[64];
    UCHAR InnerPad[64];
    ULONG Index;

    RtlZeroMemory(KeyBlock, sizeof(KeyBlock));

    if (KeyLength > sizeof(KeyBlock))
    {
        NtlmMd5Init(&Hmac->Inner);
        NtlmMd5Update(&Hmac->Inner, Key, KeyLength);
        NtlmMd5Final(&Hmac->Inner, KeyBlock);
    }
    else
    {
        RtlCopyMemory(KeyBlock, Key, KeyLength);
    }

    for (Index = 0; Index < sizeof(KeyBlock); Index++)
    {
        InnerPad[Index] = KeyBlock[Index] ^ 0x36;
        Hmac->OuterPad[Index] = KeyBlock[Index] ^ 0x5C;
    }

    NtlmMd5Init(&Hmac->Inner);
    NtlmMd5Update(&Hmac->Inner, InnerPad, sizeof(InnerPad));

    RtlSecureZeroMemory(KeyBlock, sizeof(KeyBlock));
    RtlSecureZeroMemory(InnerPad, sizeof(InnerPad));
}


VOID
NtlmHmacMd5Update(
    _Inout_ PNTLM_HMAC_MD5 Hmac,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    NtlmMd5Update(&Hmac->Inner, Data, Length);
}


VOID
NtlmHmacMd5Final(
    _Inout_ PNTLM_HMAC_MD5 Hmac,
    _Out_writes_bytes_(16) PUCHAR Digest)
{
    NTLM_MD5 Outer;
    UCHAR InnerDigest[16];

    NtlmMd5Final(&Hmac->Inner, InnerDigest);

    NtlmMd5Init(&Outer);
    NtlmMd5Update(&Outer, Hmac->OuterPad, sizeof(Hmac->OuterPad));
    NtlmMd5Update(&Outer, InnerDigest, sizeof(InnerDigest));
    NtlmMd5Final(&Outer, Digest);

    RtlSecureZeroMemory(InnerDigest, sizeof(InnerDigest));
    RtlSecureZeroMemory(Hmac, sizeof(*Hmac));
}


VOID
NtlmHmacMd5(
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(16) PUCHAR Digest)
{
    NTLM_HMAC_MD5 Hmac;

    NtlmHmacMd5Init(&Hmac, Key, KeyLength);
    NtlmHmacMd5Update(&Hmac, Data, Length);
    NtlmHmacMd5Final(&Hmac, Digest);
}


VOID
NtlmRc4Init(
    _Out_ PNTLM_RC4 Rc4,
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength)
{
    ULONG Index;
    UCHAR J = 0;
    UCHAR Swap;

    for (Index = 0; Index < 256; Index++)
        Rc4->S[Index] = (UCHAR)Index;

    for (Index = 0; Index < 256; Index++)
    {
        J = (UCHAR)(J + Rc4->S[Index] + Key[Index % KeyLength]);
        Swap = Rc4->S[Index];
        Rc4->S[Index] = Rc4->S[J];
        Rc4->S[J] = Swap;
    }

    Rc4->I = 0;
    Rc4->J = 0;
}


VOID
NtlmRc4(
    _Inout_ PNTLM_RC4 Rc4,
    _Inout_updates_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    UCHAR I = Rc4->I;
    UCHAR J = Rc4->J;
    UCHAR Swap;
    ULONG Index;

    for (Index = 0; Index < Length; Index++)
    {
        I++;
        J = (UCHAR)(J + Rc4->S[I]);
        Swap = Rc4->S[I];
        Rc4->S[I] = Rc4->S[J];
        Rc4->S[J] = Swap;
        Data[Index] ^= Rc4->S[(UCHAR)(Rc4->S[I] + Rc4->S[J])];
    }

    Rc4->I = I;
    Rc4->J = J;
}


/**
 * @brief Computes NTOWFv2, the key behind NTLMv2 responses.
 *
 * HMAC-MD5 keyed with the NT hash over the upper cased user name followed by
 * the domain name, both in UTF-16.
 */
NTSTATUS
NtlmComputeResponseKeyV2(
    _In_reads_bytes_(NTLM_HASH_LENGTH) const UCHAR *NtHash,
    _In_ PCUNICODE_STRING UserName,
    _In_ PCUNICODE_STRING Domain,
    _Out_writes_bytes_(NTLM_HASH_LENGTH) PUCHAR ResponseKey)
{
    UNICODE_STRING Upper;
    NTLM_HMAC_MD5 Hmac;
    NTSTATUS Status;

    Status = RtlUpcaseUnicodeString(&Upper, UserName, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    NtlmHmacMd5Init(&Hmac, NtHash, NTLM_HASH_LENGTH);
    NtlmHmacMd5Update(&Hmac, Upper.Buffer, Upper.Length);
    if (Domain != NULL)
        NtlmHmacMd5Update(&Hmac, Domain->Buffer, Domain->Length);
    NtlmHmacMd5Final(&Hmac, ResponseKey);

    RtlFreeUnicodeString(&Upper);
    return STATUS_SUCCESS;
}


NTSTATUS
NtlmRandom(
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    return SystemFunction036(Buffer, Length) ? STATUS_SUCCESS : STATUS_INTERNAL_ERROR;
}
