/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Session ticket protection
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

/*
 * Protected ticket layout:
 * version (4, zero) | key name (16) | IV (16) | HMAC-SHA256 (32) | AES-256-CBC body
 */
#define NSP_TICKET_NAME         16
#define NSP_TICKET_IV           16
#define NSP_TICKET_MAC          32
#define NSP_TICKET_KEY          32
#define NSP_TICKET_NAME_OFFSET  4
#define NSP_TICKET_IV_OFFSET    (NSP_TICKET_NAME_OFFSET + NSP_TICKET_NAME)
#define NSP_TICKET_MAC_OFFSET   (NSP_TICKET_IV_OFFSET + NSP_TICKET_IV)
#define NSP_TICKET_HEADER       (NSP_TICKET_MAC_OFFSET + NSP_TICKET_MAC)

static const WCHAR NspTicketRootLabel[] = L"dpaping key file provider";
static const WCHAR NspTicketCipherLabel[] = L"AES";
static const WCHAR NspTicketMacLabel[] = L"SHA256";

static
PNSP_KEY
NspTicketKey(
    _In_ NCRYPT_KEY_HANDLE Handle)
{
    PNSP_KEY Key = NspKey(Handle);

    if (!Key || Key->Kind != NspKeyTicket)
        return NULL;
    return Key;
}

static
VOID
NspTicketKdf(
    _In_reads_bytes_(KeySize) PCBYTE Key,
    _In_ SIZE_T KeySize,
    _In_ PCWSTR Label,
    _In_ SIZE_T LabelSize,
    _In_reads_bytes_(NSP_TICKET_NAME) PCBYTE Name,
    _Out_writes_bytes_(OutSize) PBYTE Out,
    _In_ SIZE_T OutSize)
{
    SymCryptSp800_108(SymCryptHmacSha256Algorithm, Key, KeySize, (PCBYTE)Label, LabelSize,
                      Name, NSP_TICKET_NAME, Out, OutSize);
}

SECURITY_STATUS
WINAPI
NspDeriveSessionTicketKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwKeyType,
    _In_reads_bytes_(cbKeyName) PBYTE pbKeyName,
    _In_ DWORD cbKeyName,
    _In_reads_bytes_(cbKeyMaterial) PBYTE pbKeyMaterial,
    _In_ DWORD cbKeyMaterial,
    _Out_ NCRYPT_KEY_HANDLE *phTicketKey,
    _In_ DWORD dwFlags)
{
    BYTE Root[32];
    PNSP_KEY Key;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phTicketKey || !pbKeyName || !pbKeyMaterial || !cbKeyMaterial)
        return NTE_INVALID_PARAMETER;
    if (dwKeyType || cbKeyName != NSP_TICKET_NAME)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    Key = NspNewKey(NspKeyTicket, 0, NULL);
    if (!Key)
        return NTE_NO_MEMORY;
    CopyMemory(Key->TicketName, pbKeyName, NSP_TICKET_NAME);

    /* The root key is derived first, then the cipher and MAC keys from it */
    NspTicketKdf(pbKeyMaterial, cbKeyMaterial, NspTicketRootLabel, sizeof(NspTicketRootLabel),
                 Key->TicketName, Root, sizeof(Root));
    NspTicketKdf(Root, sizeof(Root), NspTicketCipherLabel, sizeof(NspTicketCipherLabel),
                 Key->TicketName, Key->Secret, NSP_TICKET_KEY);
    NspTicketKdf(Root, sizeof(Root), NspTicketMacLabel, sizeof(NspTicketMacLabel),
                 Key->TicketName, Key->TicketMac, sizeof(Key->TicketMac));
    Key->SecretSize = NSP_TICKET_KEY;
    SecureZeroMemory(Root, sizeof(Root));

    *phTicketKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspGetSessionTicketProtectionHeaderSize(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwReserved,
    _Out_ DWORD *pcbHeader,
    _In_ DWORD dwFlags)
{
    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!pcbHeader || dwReserved)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    *pcbHeader = NSP_TICKET_HEADER;
    return ERROR_SUCCESS;
}

/* HMAC over the whole ticket with the MAC field taken as zero */
static
VOID
NspTicketMac(
    _In_ PNSP_KEY Key,
    _In_reads_bytes_(Size) PCBYTE Ticket,
    _In_ ULONG Size,
    _Out_writes_bytes_(NSP_TICKET_MAC) PBYTE Mac)
{
    static const BYTE Zero[NSP_TICKET_MAC] = { 0 };
    SYMCRYPT_HMAC_SHA256_EXPANDED_KEY Expanded;
    SYMCRYPT_HMAC_SHA256_STATE State;

    SymCryptHmacSha256ExpandKey(&Expanded, Key->TicketMac, sizeof(Key->TicketMac));
    SymCryptHmacSha256Init(&State, &Expanded);
    SymCryptHmacSha256Append(&State, Ticket, NSP_TICKET_MAC_OFFSET);
    SymCryptHmacSha256Append(&State, Zero, sizeof(Zero));
    SymCryptHmacSha256Append(&State, Ticket + NSP_TICKET_HEADER, Size - NSP_TICKET_HEADER);
    SymCryptHmacSha256Result(&State, Mac);
    SecureZeroMemory(&Expanded, sizeof(Expanded));
}

SECURITY_STATUS
WINAPI
NspProtectSessionTicket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspTicketKey(hTicketKey);
    SYMCRYPT_AES_EXPANDED_KEY Aes;
    BYTE Iv[NSP_TICKET_IV];
    ULONG Padded;
    ULONG Total;
    BYTE Pad;
    PBYTE Body;

    if (!NspProvider(hSslProvider) || !Key)
        return NTE_INVALID_HANDLE;
    if (!pbInput || !cbInput || !pcbOutput)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    /* PKCS #7 padding always adds at least one byte */
    Padded = (cbInput / NSP_TICKET_IV + 1) * NSP_TICKET_IV;
    Total = NSP_TICKET_HEADER + Padded;
    if (!pbOutput)
    {
        *pcbOutput = Total;
        return ERROR_SUCCESS;
    }
    if (*pcbOutput < Total)
        return NTE_BUFFER_TOO_SMALL;
    if (pbInput < pbOutput + *pcbOutput && pbOutput < pbInput + cbInput)
        return NTE_BUFFERS_OVERLAP;

    if (!NspRandom(Iv, sizeof(Iv)))
        return NTE_INTERNAL_ERROR;

    ZeroMemory(pbOutput, NSP_TICKET_HEADER);
    CopyMemory(pbOutput + NSP_TICKET_NAME_OFFSET, Key->TicketName, NSP_TICKET_NAME);
    CopyMemory(pbOutput + NSP_TICKET_IV_OFFSET, Iv, sizeof(Iv));

    Body = pbOutput + NSP_TICKET_HEADER;
    Pad = (BYTE)(Padded - cbInput);
    CopyMemory(Body, pbInput, cbInput);
    FillMemory(Body + cbInput, Pad, Pad);

    SymCryptAesExpandKey(&Aes, Key->Secret, NSP_TICKET_KEY);
    SymCryptAesCbcEncrypt(&Aes, Iv, Body, Body, Padded);
    SecureZeroMemory(&Aes, sizeof(Aes));

    NspTicketMac(Key, pbOutput, Total, pbOutput + NSP_TICKET_MAC_OFFSET);
    *pcbOutput = Total;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspUnprotectSessionTicket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspTicketKey(hTicketKey);
    SYMCRYPT_AES_EXPANDED_KEY Aes;
    BYTE Mac[NSP_TICKET_MAC];
    BYTE Iv[NSP_TICKET_IV];
    ULONG Size;
    ULONG Pad;
    ULONG i;
    PBYTE Plain;
    SECURITY_STATUS Status = ERROR_SUCCESS;

    if (!NspProvider(hSslProvider) || !Key)
        return NTE_INVALID_HANDLE;
    if (!pbInput || cbInput < NSP_TICKET_NAME_OFFSET + NSP_TICKET_NAME || !pbOutput || !pcbOutput || !*pcbOutput)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (*(UNALIGNED ULONG *)pbInput != 0 ||
        memcmp(pbInput + NSP_TICKET_NAME_OFFSET, Key->TicketName, NSP_TICKET_NAME))
    {
        return NTE_INVALID_PARAMETER;
    }
    if (cbInput <= NSP_TICKET_HEADER)
        return NTE_BUFFER_TOO_SMALL;

    Size = cbInput - NSP_TICKET_HEADER;
    if (Size % NSP_TICKET_IV)
        return NTE_BAD_DATA;

    NspTicketMac(Key, pbInput, cbInput, Mac);
    if (!SymCryptEqual(Mac, pbInput + NSP_TICKET_MAC_OFFSET, sizeof(Mac)))
        return SEC_E_UNSUPPORTED_FUNCTION;

    Plain = NspAlloc(Size);
    if (!Plain)
        return NTE_NO_MEMORY;

    CopyMemory(Iv, pbInput + NSP_TICKET_IV_OFFSET, sizeof(Iv));
    SymCryptAesExpandKey(&Aes, Key->Secret, NSP_TICKET_KEY);
    SymCryptAesCbcDecrypt(&Aes, Iv, pbInput + NSP_TICKET_HEADER, Plain, Size);
    SecureZeroMemory(&Aes, sizeof(Aes));

    Pad = Plain[Size - 1];
    if (!Pad || Pad > NSP_TICKET_IV)
    {
        Status = NTE_BAD_DATA;
        goto Done;
    }
    for (i = Size - Pad; i < Size; i++)
    {
        if (Plain[i] != Pad)
        {
            Status = NTE_BAD_DATA;
            goto Done;
        }
    }

    Size -= Pad;
    if (*pcbOutput < Size)
    {
        Status = NTE_BUFFER_TOO_SMALL;
        goto Done;
    }
    CopyMemory(pbOutput, Plain, Size);
    *pcbOutput = Size;

Done:
    NspFreeSecure(Plain, cbInput - NSP_TICKET_HEADER);
    return Status;
}
