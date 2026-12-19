/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Record framing, alerts and status mapping
 */

#include "schanp.h"

SECURITY_STATUS
SchanQueueRecord(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Type,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size)
{
    SECURITY_STATUS Status;
    SIZE_T Chunk;
    USHORT Version = Ctx->Version;

    /* TLS 1.3 records keep the TLS 1.2 version on the wire */
    if (!Version || Version == TLS_VERSION_1_3)
        Version = TLS_VERSION_1_2;

    do
    {
        Chunk = min(Size, SCHAN_MAX_PLAINTEXT);
        Status = SchanSealRecord(&Ctx->Write, Type, Version, Data, Chunk, &Ctx->Output);
        if (Status != SEC_E_OK)
            return Status;
        Data += Chunk;
        Size -= Chunk;
    } while (Size);

    return SEC_E_OK;
}

SECURITY_STATUS
SchanQueueAlert(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Level,
    _In_ UCHAR Number)
{
    BYTE Alert[2];

    Alert[0] = Level;
    Alert[1] = Number;
    return SchanQueueRecord(Ctx, TLS_CONTENT_ALERT, Alert, sizeof(Alert));
}

SECURITY_STATUS
SchanAlertToStatus(
    _In_ UCHAR Level,
    _In_ UCHAR Number)
{
    if (Level == TLS_ALERT_LEVEL_WARNING)
    {
        if (Number == TLS1_ALERT_CLOSE_NOTIFY)
            return SEC_I_CONTEXT_EXPIRED;
        if (Number == TLS1_ALERT_NO_RENEGOTIATION)
            return SEC_I_NO_RENEGOTIATION;
        return SEC_E_OK;
    }

    switch (Number)
    {
        case TLS1_ALERT_BAD_RECORD_MAC:
        case TLS1_ALERT_DECOMPRESSION_FAIL:
            return SEC_E_MESSAGE_ALTERED;
        case TLS1_ALERT_DECRYPTION_FAILED:
        case TLS1_ALERT_DECRYPT_ERROR:
            return SEC_E_DECRYPT_FAILURE;
        case TLS1_ALERT_BAD_CERTIFICATE:
        case TLS1_ALERT_UNSUPPORTED_CERT:
        case TLS1_ALERT_CERTIFICATE_UNKNOWN:
            return SEC_E_CERT_UNKNOWN;
        case TLS1_ALERT_CERTIFICATE_REVOKED:
            return CRYPT_E_REVOKED;
        case TLS1_ALERT_CERTIFICATE_EXPIRED:
            return SEC_E_CERT_EXPIRED;
        case TLS1_ALERT_UNKNOWN_CA:
            return SEC_E_UNTRUSTED_ROOT;
        case TLS1_ALERT_ACCESS_DENIED:
            return SEC_E_LOGON_DENIED;
        case TLS1_ALERT_PROTOCOL_VERSION:
            return SEC_E_UNSUPPORTED_FUNCTION;
        case TLS1_ALERT_INSUFFIENT_SECURITY:
            return SEC_E_ALGORITHM_MISMATCH;
        case TLS1_ALERT_INTERNAL_ERROR:
            return SEC_E_INTERNAL_ERROR;
        case TLS1_ALERT_NO_APP_PROTOCOL:
            return SEC_E_APPLICATION_PROTOCOL_MISMATCH;
        default:
            return SEC_E_ILLEGAL_MESSAGE;
    }
}

UCHAR
SchanStatusToAlert(
    _In_ SECURITY_STATUS Status)
{
    switch (Status)
    {
        case SEC_E_MESSAGE_ALTERED:
            return TLS1_ALERT_BAD_RECORD_MAC;
        case SEC_E_DECRYPT_FAILURE:
            return TLS1_ALERT_DECRYPT_ERROR;
        case SEC_E_ALGORITHM_MISMATCH:
        case SEC_E_NO_CREDENTIALS:
            return TLS1_ALERT_HANDSHAKE_FAILURE;
        case SEC_E_UNSUPPORTED_FUNCTION:
            return TLS1_ALERT_PROTOCOL_VERSION;
        case SEC_E_CERT_UNKNOWN:
            return TLS1_ALERT_BAD_CERTIFICATE;
        case SEC_E_INTERNAL_ERROR:
        case SEC_E_INSUFFICIENT_MEMORY:
            return TLS1_ALERT_INTERNAL_ERROR;
        case SEC_E_ILLEGAL_MESSAGE:
            return TLS1_ALERT_DECODE_ERROR;
        default:
            return TLS1_ALERT_UNEXPECTED_MESSAGE;
    }
}

SECURITY_STATUS
SchanScanRecord(
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size,
    _Out_ PSIZE_T Needed)
{
    SIZE_T Body;

    if (Size < SCHAN_RECORD_HEADER)
    {
        *Needed = SCHAN_RECORD_HEADER;
        return SEC_E_INCOMPLETE_MESSAGE;
    }

    Body = ((SIZE_T)Data[3] << 8) | Data[4];
    *Needed = SCHAN_RECORD_HEADER + Body;

    if (Data[0] < TLS_CONTENT_CCS || Data[0] > TLS_CONTENT_APPDATA || Data[1] != 3)
        return SEC_E_ILLEGAL_MESSAGE;
    if (Body > SCHAN_MAX_RECORD_BODY)
        return SEC_E_ILLEGAL_MESSAGE;
    if (Size < *Needed)
        return SEC_E_INCOMPLETE_MESSAGE;
    return SEC_E_OK;
}
