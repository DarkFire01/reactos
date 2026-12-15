/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM hashing and RC4 helpers
 */

#pragma once

#define NTLM_HASH_LENGTH 16

typedef struct _NTLM_MD5
{
    ULONG Count[2];
    ULONG State[4];
    UCHAR Input[64];
    UCHAR Digest[16];
} NTLM_MD5, *PNTLM_MD5;

typedef struct _NTLM_HMAC_MD5
{
    NTLM_MD5 Inner;
    UCHAR OuterPad[64];
} NTLM_HMAC_MD5, *PNTLM_HMAC_MD5;

typedef struct _NTLM_RC4
{
    UCHAR S[256];
    UCHAR I;
    UCHAR J;
} NTLM_RC4, *PNTLM_RC4;

VOID
NtlmMd5Init(
    _Out_ PNTLM_MD5 Md5);

VOID
NtlmMd5Update(
    _Inout_ PNTLM_MD5 Md5,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
NtlmMd5Final(
    _Inout_ PNTLM_MD5 Md5,
    _Out_writes_bytes_(16) PUCHAR Digest);

VOID
NtlmMd4(
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(16) PUCHAR Digest);

VOID
NtlmHmacMd5Init(
    _Out_ PNTLM_HMAC_MD5 Hmac,
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength);

VOID
NtlmHmacMd5Update(
    _Inout_ PNTLM_HMAC_MD5 Hmac,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
NtlmHmacMd5Final(
    _Inout_ PNTLM_HMAC_MD5 Hmac,
    _Out_writes_bytes_(16) PUCHAR Digest);

VOID
NtlmHmacMd5(
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(16) PUCHAR Digest);

VOID
NtlmRc4Init(
    _Out_ PNTLM_RC4 Rc4,
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength);

VOID
NtlmRc4(
    _Inout_ PNTLM_RC4 Rc4,
    _Inout_updates_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length);

NTSTATUS
NtlmComputeResponseKeyV2(
    _In_reads_bytes_(NTLM_HASH_LENGTH) const UCHAR *NtHash,
    _In_ PCUNICODE_STRING UserName,
    _In_ PCUNICODE_STRING Domain,
    _Out_writes_bytes_(NTLM_HASH_LENGTH) PUCHAR ResponseKey);

NTSTATUS
NtlmRandom(
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);
