/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Record protection
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

#define NSP_DTLS_HEADER_SIZE    13
#define NSP_MAX_INNER           (NSP_MAX_PLAINTEXT + 1)
#define NSP_MIN_RECORD13        (NSP_HEADER_SIZE + 1 + NSP_AEAD_TAG)
#define NSP_MAX_RECORD13        (NSP_HEADER_SIZE + NSP_MAX_PLAINTEXT + 256)

static
BOOLEAN
NspIsDtls(
    _In_ ULONG Version)
{
    return (Version >> 8) == 0xFE && Version <= 0xFEFF;
}

static
PCSYMCRYPT_BLOCKCIPHER
NspBlockCipher(
    _In_ NSP_BULK Bulk)
{
    switch (Bulk)
    {
        case NspBulkAesCbc:
            return SymCryptAesBlockCipher;
        case NspBulkDesCbc:
            return SymCryptDesBlockCipher;
        case NspBulk3DesCbc:
            return SymCrypt3DesBlockCipher;
        default:
            return NULL;
    }
}

SECURITY_STATUS
NspRecordSetup(
    _Inout_ PNSP_KEY Key,
    _In_reads_bytes_opt_(MacSize) PCBYTE MacKey,
    _In_ ULONG MacSize,
    _In_reads_bytes_(Key->Suite->KeyBytes) PCBYTE CipherKey,
    _In_reads_bytes_opt_(IvSize) PCBYTE Iv,
    _In_ ULONG IvSize)
{
    PCNSP_SUITE Suite = Key->Suite;
    PNSP_RECORD Record;
    SYMCRYPT_ERROR Error = SYMCRYPT_NO_ERROR;

    if (IvSize > sizeof(Record->Chain))
        return NTE_INVALID_PARAMETER;

    Record = NspAlloc(sizeof(*Record));
    if (!Record)
        return NTE_NO_MEMORY;

    if (MacSize && Key->Protocol != NSP_TLS1_3)
    {
        Record->Mac = NspMacAlgorithm(Suite->MacHash);
        if (!Record->Mac)
        {
            NspFree(Record);
            return NTE_NOT_SUPPORTED;
        }
        Record->MacSize = MacSize;
        Record->Mac->expandKeyFunc(&Record->MacKey, MacKey, MacSize);
    }

    switch (Suite->Bulk)
    {
        case NspBulkAesGcm:
            Error = SymCryptGcmExpandKey(&Record->Cipher.Gcm, SymCryptAesBlockCipher, CipherKey, Suite->KeyBytes);
            break;

        case NspBulkChaCha:
            CopyMemory(Record->Cipher.Raw, CipherKey, Suite->KeyBytes);
            break;

        case NspBulkAesCbc:
            Error = SymCryptAesExpandKey(&Record->Cipher.Aes, CipherKey, Suite->KeyBytes);
            break;

        case NspBulkDesCbc:
            Error = SymCryptDesExpandKey(&Record->Cipher.Des, CipherKey, Suite->KeyBytes);
            break;

        case NspBulk3DesCbc:
            Error = SymCrypt3DesExpandKey(&Record->Cipher.TripleDes, CipherKey, Suite->KeyBytes);
            break;

        case NspBulkRc4:
            Error = SymCryptRc4Init(&Record->Cipher.Rc4, CipherKey, Suite->KeyBytes);
            break;

        default:
            break;
    }
    if (Error != SYMCRYPT_NO_ERROR)
    {
        NspFreeSecure(Record, sizeof(*Record));
        return NTE_INTERNAL_ERROR;
    }

    /* GCM salt, TLS 1.3 static IV, or the TLS 1.0 CBC chain */
    if (IvSize)
    {
        if (Suite->Bulk == NspBulkAesGcm || Suite->Bulk == NspBulkChaCha)
            CopyMemory(Record->Iv, Iv, min(IvSize, sizeof(Record->Iv)));
        else
            CopyMemory(Record->Chain, Iv, IvSize);
    }

    NspRecordFree(Key);
    Key->Record = Record;
    return ERROR_SUCCESS;
}

VOID
NspRecordFree(
    _Inout_ PNSP_KEY Key)
{
    if (Key->Record)
    {
        NspFreeSecure(Key->Record, sizeof(*Key->Record));
        Key->Record = NULL;
    }
}

/* seq_num, type, version and length as covered by the MAC or AEAD */
static
VOID
NspPseudoHeader(
    _Out_writes_bytes_(13) PBYTE Header,
    _In_ ULONGLONG Sequence,
    _In_ BYTE Type,
    _In_ ULONG Version,
    _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < 8; i++)
        Header[i] = (BYTE)(Sequence >> (56 - 8 * i));
    Header[8] = Type;
    Header[9] = (BYTE)(Version >> 8);
    Header[10] = (BYTE)Version;
    Header[11] = (BYTE)(Length >> 8);
    Header[12] = (BYTE)Length;
}

static
VOID
NspComputeMac(
    _Inout_ PNSP_RECORD Record,
    _In_reads_bytes_(13) PCBYTE Pseudo,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ ULONG Size,
    _Out_writes_bytes_(Record->MacSize) PBYTE Mac)
{
    Record->Mac->initFunc(&Record->MacState, &Record->MacKey);
    Record->Mac->appendFunc(&Record->MacState, Pseudo, 13);
    Record->Mac->appendFunc(&Record->MacState, Data, Size);
    Record->Mac->resultFunc(&Record->MacState, Mac);
}

static
BOOLEAN
NspOverlaps(
    _In_reads_bytes_(InSize) PCBYTE In,
    _In_ SIZE_T InSize,
    _In_reads_bytes_(OutSize) PCBYTE Out,
    _In_ SIZE_T OutSize)
{
    return In < Out + OutSize && Out < In + InSize;
}

static
VOID
NspTls13Nonce(
    _In_ PNSP_RECORD Record,
    _In_ ULONGLONG Sequence,
    _Out_writes_bytes_(NSP_TLS13_IV) PBYTE Nonce)
{
    ULONG i;

    CopyMemory(Nonce, Record->Iv, NSP_TLS13_IV);
    for (i = 0; i < 8; i++)
        Nonce[NSP_TLS13_IV - 1 - i] ^= (BYTE)(Sequence >> (8 * i));
}

static
SECURITY_STATUS
NspEncrypt13(
    _In_ PNSP_KEY Key,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwContentType)
{
    PNSP_RECORD Record = Key->Record;
    BYTE Nonce[NSP_TLS13_IV];
    ULONG Body = cbInput + NSP_AEAD_TAG;
    PBYTE Inner = pbOutput + NSP_HEADER_SIZE;

    if (Key->Stage != NspStageWrite)
        return NTE_NOT_SUPPORTED;
    if (!cbInput || cbInput > NSP_MAX_INNER)
        return NTE_BAD_DATA;
    if (cbOutput < NSP_HEADER_SIZE + Body)
        return NTE_BUFFER_TOO_SMALL;
    if (pbInput != Inner && NspOverlaps(pbInput, cbInput, pbOutput, cbOutput))
        return NTE_BUFFERS_OVERLAP;

    pbOutput[0] = (BYTE)dwContentType;
    pbOutput[1] = (BYTE)(NSP_TLS1_2 >> 8);
    pbOutput[2] = (BYTE)NSP_TLS1_2;
    pbOutput[3] = (BYTE)(Body >> 8);
    pbOutput[4] = (BYTE)Body;

    NspTls13Nonce(Record, SequenceNumber, Nonce);
    if (Key->Suite->Bulk == NspBulkChaCha)
    {
        if (SymCryptChaCha20Poly1305Encrypt(Record->Cipher.Raw, 32, Nonce, sizeof(Nonce),
                                            pbOutput, NSP_HEADER_SIZE, pbInput, Inner, cbInput,
                                            Inner + cbInput, NSP_AEAD_TAG) != SYMCRYPT_NO_ERROR)
        {
            return NTE_INTERNAL_ERROR;
        }
    }
    else
    {
        SymCryptGcmEncrypt(&Record->Cipher.Gcm, Nonce, sizeof(Nonce), pbOutput, NSP_HEADER_SIZE,
                           pbInput, Inner, cbInput, Inner + cbInput, NSP_AEAD_TAG);
    }

    *pcbResult = NSP_HEADER_SIZE + Body;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspDecrypt13(
    _In_ PNSP_KEY Key,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber)
{
    PNSP_RECORD Record = Key->Record;
    BYTE Nonce[NSP_TLS13_IV];
    ULONG Length;
    SYMCRYPT_ERROR Error;

    if (Key->Stage != NspStageWrite)
        return NTE_NOT_SUPPORTED;
    if (cbInput < NSP_MIN_RECORD13 || cbInput > NSP_MAX_RECORD13)
        return NTE_BAD_DATA;
    if (pbOutput != pbInput + NSP_HEADER_SIZE && NspOverlaps(pbInput, cbInput, pbOutput, cbOutput))
        return NTE_BUFFERS_OVERLAP;
    if (NspIsDtls((pbInput[1] << 8) | pbInput[2]))
        return NTE_BAD_DATA;

    Length = (pbInput[3] << 8) | pbInput[4];
    if (Length <= NSP_AEAD_TAG || Length + NSP_HEADER_SIZE != cbInput)
        return NTE_BAD_DATA;
    Length -= NSP_AEAD_TAG;
    if (cbOutput < Length)
        return NTE_BUFFER_TOO_SMALL;

    NspTls13Nonce(Record, SequenceNumber, Nonce);
    if (Key->Suite->Bulk == NspBulkChaCha)
    {
        Error = SymCryptChaCha20Poly1305Decrypt(Record->Cipher.Raw, 32, Nonce, sizeof(Nonce),
                                                pbInput, NSP_HEADER_SIZE, pbInput + NSP_HEADER_SIZE,
                                                pbOutput, Length, pbInput + NSP_HEADER_SIZE + Length,
                                                NSP_AEAD_TAG);
    }
    else
    {
        Error = SymCryptGcmDecrypt(&Record->Cipher.Gcm, Nonce, sizeof(Nonce), pbInput, NSP_HEADER_SIZE,
                                   pbInput + NSP_HEADER_SIZE, pbOutput, Length,
                                   pbInput + NSP_HEADER_SIZE + Length, NSP_AEAD_TAG);
    }
    if (Error != SYMCRYPT_NO_ERROR)
        return STATUS_AUTH_TAG_MISMATCH;

    *pcbResult = Length;
    return ERROR_SUCCESS;
}

/* Writes the record header and returns its size */
static
ULONG
NspWriteHeader(
    _Out_writes_bytes_(NSP_DTLS_HEADER_SIZE) PBYTE Out,
    _In_ BYTE Type,
    _In_ ULONG Version,
    _In_ ULONGLONG Sequence,
    _In_ ULONG Length)
{
    ULONG Pos = 0;
    ULONG i;

    Out[Pos++] = Type;
    Out[Pos++] = (BYTE)(Version >> 8);
    Out[Pos++] = (BYTE)Version;
    if (NspIsDtls(Version))
    {
        for (i = 0; i < 8; i++)
            Out[Pos++] = (BYTE)(Sequence >> (56 - 8 * i));
    }
    Out[Pos++] = (BYTE)(Length >> 8);
    Out[Pos++] = (BYTE)Length;
    return Pos;
}

static
SECURITY_STATUS
NspEncrypt12(
    _In_ PNSP_KEY Key,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwContentType)
{
    PNSP_RECORD Record = Key->Record;
    PCNSP_SUITE Suite = Key->Suite;
    PCSYMCRYPT_BLOCKCIPHER Block = NspBlockCipher(Suite->Bulk);
    ULONG HeaderSize = NspIsDtls(Key->Protocol) ? NSP_DTLS_HEADER_SIZE : NSP_HEADER_SIZE;
    ULONG Explicit = 0;
    ULONG Pad = 0;
    ULONG Body;
    BYTE Pseudo[13];
    BYTE Nonce[12];
    PBYTE Data;
    PBYTE Iv;

    if (cbInput > NSP_MAX_PLAINTEXT)
        return NTE_BAD_DATA;
    if (Key->Protocol == 0x0300)
        return NTE_NOT_SUPPORTED;

    if (Suite->Bulk == NspBulkAesGcm)
    {
        Explicit = NSP_GCM_EXPLICIT;
    }
    else if (Block)
    {
        if (Key->Protocol >= NSP_TLS1_1)
            Explicit = Suite->BlockSize;
        Pad = Suite->BlockSize - (cbInput + Record->MacSize) % Suite->BlockSize;
    }

    Body = Explicit + cbInput + (Suite->Bulk == NspBulkAesGcm ? NSP_AEAD_TAG : Record->MacSize) + Pad;
    if (cbOutput < HeaderSize + Body)
        return NTE_BUFFER_TOO_SMALL;

    Data = pbOutput + HeaderSize + Explicit;
    if (pbInput == pbOutput + HeaderSize && Explicit)
    {
        MoveMemory(Data, pbInput, cbInput);
        pbInput = Data;
    }
    else if (pbInput != Data && NspOverlaps(pbInput, cbInput, pbOutput, cbOutput))
    {
        return NTE_BUFFERS_OVERLAP;
    }

    NspWriteHeader(pbOutput, (BYTE)dwContentType, Key->Protocol, SequenceNumber, Body);
    NspPseudoHeader(Pseudo, SequenceNumber, (BYTE)dwContentType, Key->Protocol, cbInput);

    if (Suite->Bulk == NspBulkAesGcm)
    {
        /* The explicit nonce carries the sequence number */
        CopyMemory(Nonce, Record->Iv, 4);
        CopyMemory(Nonce + 4, Pseudo, NSP_GCM_EXPLICIT);
        CopyMemory(pbOutput + HeaderSize, Pseudo, NSP_GCM_EXPLICIT);
        SymCryptGcmEncrypt(&Record->Cipher.Gcm, Nonce, sizeof(Nonce), Pseudo, sizeof(Pseudo),
                           pbInput, Data, cbInput, Data + cbInput, NSP_AEAD_TAG);
        *pcbResult = HeaderSize + Body;
        return ERROR_SUCCESS;
    }

    if (pbInput != Data)
        CopyMemory(Data, pbInput, cbInput);
    if (Record->Mac)
        NspComputeMac(Record, Pseudo, Data, cbInput, Data + cbInput);

    if (Block)
    {
        FillMemory(Data + cbInput + Record->MacSize, Pad, (BYTE)(Pad - 1));
        if (Explicit)
        {
            Iv = pbOutput + HeaderSize;
            if (!NspRandom(Iv, Explicit))
                return NTE_INTERNAL_ERROR;
            CopyMemory(Record->Chain, Iv, Explicit);
        }
        SymCryptCbcEncrypt(Block, &Record->Cipher, Record->Chain, Data, Data,
                           cbInput + Record->MacSize + Pad);
    }
    else if (Suite->Bulk == NspBulkRc4)
    {
        SymCryptRc4Crypt(&Record->Cipher.Rc4, Data, Data, cbInput + Record->MacSize);
    }

    *pcbResult = HeaderSize + Body;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspDecrypt12(
    _In_ PNSP_KEY Key,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber)
{
    PNSP_RECORD Record = Key->Record;
    PCNSP_SUITE Suite = Key->Suite;
    PCSYMCRYPT_BLOCKCIPHER Block = NspBlockCipher(Suite->Bulk);
    ULONG Version;
    ULONG HeaderSize;
    ULONG Explicit = 0;
    ULONG Body;
    ULONG Length;
    ULONG Pad;
    BYTE Type;
    BYTE Pseudo[13];
    BYTE Nonce[12];
    BYTE Mac[NSP_MAX_HASH];
    PBYTE Cipher;
    SYMCRYPT_ERROR Error;

    if (Key->Protocol == 0x0300)
        return NTE_NOT_SUPPORTED;
    if (cbInput < NSP_HEADER_SIZE)
        return NTE_BAD_DATA;

    Version = (pbInput[1] << 8) | pbInput[2];
    if (NspIsDtls(Version) != NspIsDtls(Key->Protocol))
        return NTE_BAD_DATA;
    if (NspIsDtls(Version))
    {
        if (cbInput < NSP_DTLS_HEADER_SIZE)
            return NTE_BAD_DATA;
        HeaderSize = NSP_DTLS_HEADER_SIZE;
        Body = (pbInput[11] << 8) | pbInput[12];
    }
    else
    {
        if (Version < 0x0300 || Version > NSP_TLS1_2)
            return NTE_BAD_DATA;
        HeaderSize = NSP_HEADER_SIZE;
        Body = (pbInput[3] << 8) | pbInput[4];
    }
    if (HeaderSize + Body != cbInput)
        return NTE_BAD_DATA;

    Type = pbInput[0];
    Cipher = pbInput + HeaderSize;

    if (Suite->Bulk == NspBulkAesGcm)
    {
        if (Body < NSP_GCM_EXPLICIT + NSP_AEAD_TAG)
            return NTE_BAD_DATA;
        Length = Body - NSP_GCM_EXPLICIT - NSP_AEAD_TAG;
        if (cbOutput < Length)
            return NTE_BUFFER_TOO_SMALL;
        if (pbOutput != Cipher + NSP_GCM_EXPLICIT && NspOverlaps(pbInput, cbInput, pbOutput, cbOutput))
            return NTE_BUFFERS_OVERLAP;

        NspPseudoHeader(Pseudo, SequenceNumber, Type, Key->Protocol, Length);
        CopyMemory(Nonce, Record->Iv, 4);
        CopyMemory(Nonce + 4, Cipher, NSP_GCM_EXPLICIT);
        if (SymCryptGcmDecrypt(&Record->Cipher.Gcm, Nonce, sizeof(Nonce), Pseudo, sizeof(Pseudo),
                               Cipher + NSP_GCM_EXPLICIT, pbOutput, Length,
                               Cipher + NSP_GCM_EXPLICIT + Length, NSP_AEAD_TAG) != SYMCRYPT_NO_ERROR)
        {
            return NTE_DECRYPTION_FAILURE;
        }
        *pcbResult = Length;
        return ERROR_SUCCESS;
    }

    if (Block && Key->Protocol >= NSP_TLS1_1)
        Explicit = Suite->BlockSize;
    if (Body < Explicit + Record->MacSize)
        return NTE_DECRYPTION_FAILURE;
    Body -= Explicit;
    if (Block && (!Body || Body % Suite->BlockSize))
        return NTE_DECRYPTION_FAILURE;
    if (cbOutput < Body)
        return NTE_BUFFER_TOO_SMALL;
    if (pbOutput != Cipher + Explicit && NspOverlaps(pbInput, cbInput, pbOutput, cbOutput))
        return NTE_BUFFERS_OVERLAP;

    if (Block)
    {
        if (Explicit)
            CopyMemory(Record->Chain, Cipher, Explicit);
        SymCryptCbcDecrypt(Block, &Record->Cipher, Record->Chain, Cipher + Explicit, pbOutput, Body);

        Pad = pbOutput[Body - 1];
        if (Pad + 1 + Record->MacSize > Body)
            Length = 0;
        else
            Length = Body - Record->MacSize - Pad - 1;

        NspPseudoHeader(Pseudo, SequenceNumber, Type, Key->Protocol, Length);
        Record->Mac->initFunc(&Record->MacState, &Record->MacKey);
        Record->Mac->appendFunc(&Record->MacState, Pseudo, sizeof(Pseudo));
        Error = SymCryptTlsCbcHmacVerify(Record->Mac, &Record->MacKey, &Record->MacState, pbOutput, Body);
        if (Error != SYMCRYPT_NO_ERROR)
            return NTE_DECRYPTION_FAILURE;
        *pcbResult = Length;
        return ERROR_SUCCESS;
    }

    if (Suite->Bulk == NspBulkRc4)
        SymCryptRc4Crypt(&Record->Cipher.Rc4, Cipher, pbOutput, Body);
    else if (pbOutput != Cipher)
        MoveMemory(pbOutput, Cipher, Body);

    Length = Body - Record->MacSize;
    if (Record->Mac)
    {
        NspPseudoHeader(Pseudo, SequenceNumber, Type, Key->Protocol, Length);
        NspComputeMac(Record, Pseudo, pbOutput, Length, Mac);
        if (!SymCryptEqual(Mac, pbOutput + Length, Record->MacSize))
            return NTE_DECRYPTION_FAILURE;
    }

    *pcbResult = Length;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspEncryptPacket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwContentType,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspKey(hKey);

    if (!NspProvider(hSslProvider) || !Key)
        return NTE_INVALID_HANDLE;
    if (!pbInput || cbInput > 0x8000 || !pbOutput || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (Key->Kind != NspKeyRecord || !Key->Record)
        return NTE_INVALID_HANDLE;

    if (Key->Protocol == NSP_TLS1_3)
        return NspEncrypt13(Key, pbInput, cbInput, pbOutput, cbOutput, pcbResult, SequenceNumber, dwContentType);
    return NspEncrypt12(Key, pbInput, cbInput, pbOutput, cbOutput, pcbResult, SequenceNumber, dwContentType);
}

SECURITY_STATUS
WINAPI
NspDecryptPacket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspKey(hKey);

    if (!NspProvider(hSslProvider) || !Key)
        return NTE_INVALID_HANDLE;
    if (!pbInput || !cbInput || cbInput > 0x10000 || !pbOutput || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (Key->Kind != NspKeyRecord || !Key->Record)
        return NTE_INVALID_HANDLE;

    if (Key->Protocol == NSP_TLS1_3)
        return NspDecrypt13(Key, pbInput, cbInput, pbOutput, cbOutput, pcbResult, SequenceNumber);
    return NspDecrypt12(Key, pbInput, cbInput, pbOutput, cbOutput, pcbResult, SequenceNumber);
}
