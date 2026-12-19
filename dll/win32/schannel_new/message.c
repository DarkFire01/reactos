/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     EncryptMessage and DecryptMessage for stream contexts
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

typedef struct _SCHAN_SEAL_BUFFERS
{
    PSecBuffer Header;
    PSecBuffer Data;
    PSecBuffer Trailer;
} SCHAN_SEAL_BUFFERS, *PSCHAN_SEAL_BUFFERS;

typedef struct _SCHAN_OPEN_BUFFERS
{
    PSecBuffer Data;
    PSecBuffer Empty[3];
    PSecBuffer Alert;
} SCHAN_OPEN_BUFFERS, *PSCHAN_OPEN_BUFFERS;

static
VOID
SchanPickSealBuffers(
    _In_ PSecBufferDesc Message,
    _Out_ PSCHAN_SEAL_BUFFERS Pick)
{
    ULONG i;
    PSecBuffer Buffer;

    ZeroMemory(Pick, sizeof(*Pick));

    for (i = 0; i < Message->cBuffers; i++)
    {
        Buffer = &Message->pBuffers[i];
        switch (Buffer->BufferType)
        {
            case SECBUFFER_STREAM_HEADER:
                Pick->Header = Buffer;
                break;

            case SECBUFFER_DATA:
                Pick->Data = Buffer;
                if (!Pick->Header)
                    Pick->Header = Buffer;
                break;

            /* A token stands in for the header first and the trailer second */
            case SECBUFFER_TOKEN:
                if (!Pick->Header)
                    Pick->Header = Buffer;
                else if (!Pick->Trailer)
                    Pick->Trailer = Buffer;
                break;

            case SECBUFFER_STREAM_TRAILER:
                Pick->Trailer = Buffer;
                break;
        }
    }
}

/* Writes the sealed record across header, data and trailer as Windows does */
static
VOID
SchanScatterRecord(
    _In_ PSCHAN_SEAL_BUFFERS Pick,
    _In_reads_bytes_(Size) PCBYTE Record,
    _In_ SIZE_T Size)
{
    ULONG Part, Left = (ULONG)Size;

    Part = min(Left, Pick->Header->cbBuffer);
    CopyMemory(Pick->Header->pvBuffer, Record, Part);
    Pick->Header->cbBuffer = Part;
    Record += Part;
    Left -= Part;

    Part = min(Left, Pick->Data->cbBuffer);
    if (Part)
        MoveMemory(Pick->Data->pvBuffer, Record, Part);
    Pick->Data->cbBuffer = Part;
    Record += Part;
    Left -= Part;

    if (Pick->Trailer)
    {
        Part = min(Left, Pick->Trailer->cbBuffer);
        if (Part)
            CopyMemory(Pick->Trailer->pvBuffer, Record, Part);
        Pick->Trailer->cbBuffer = Part;
    }
}

static
BOOLEAN
SchanIsKnownAlert(
    _In_ UCHAR Number)
{
    static const UCHAR Known[] =
    {
        0, 10, 20, 21, 22, 30, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51,
        60, 70, 71, 80, 86, 90, 100, 109, 110, 111, 112, 113, 114, 115, 116, 120
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Known); i++)
    {
        if (Known[i] == Number)
            return TRUE;
    }
    return FALSE;
}

static
SECURITY_STATUS
SchanSealStream(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ ULONG Qop,
    _Inout_ PSecBufferDesc Message)
{
    SCHAN_SEAL_BUFFERS Pick;
    SCHAN_BUF Record = { 0 };
    ULONGLONG Capacity;
    PCBYTE Plain;
    ULONG PlainSize;
    UCHAR Type = TLS_CONTENT_APPDATA;
    BOOLEAN KeyUpdate;
    SIZE_T Needed;
    SECURITY_STATUS Status;

    SchanPickSealBuffers(Message, &Pick);
    if (!Pick.Header || !Pick.Data)
        return SEC_E_INVALID_TOKEN;

    Capacity = (ULONGLONG)Pick.Header->cbBuffer + Pick.Data->cbBuffer;
    if (Pick.Trailer)
        Capacity += Pick.Trailer->cbBuffer;
    if (Capacity > MAXDWORD)
        return SEC_E_INVALID_PARAMETER;

    Plain = Pick.Data->pvBuffer;
    PlainSize = Pick.Data->cbBuffer;

    if (PlainSize && !Plain)
        return SEC_E_INVALID_TOKEN;

    if (Qop == SECQOP_WRAP_OOB_DATA)
    {
        if (PlainSize == 2 && Plain[0] >= TLS_ALERT_LEVEL_WARNING &&
            Plain[0] <= TLS_ALERT_LEVEL_FATAL && SchanIsKnownAlert(Plain[1]))
        {
            Type = TLS_CONTENT_ALERT;
        }
        else if (Ctx->Server && PlainSize == 4 && !Plain[0] && !Plain[1] && !Plain[2] && !Plain[3])
        {
            Type = TLS_CONTENT_HANDSHAKE;
        }
        else if (!Ctx->Server && PlainSize == 0)
        {
            Type = TLS_CONTENT_APPDATA;
        }
        else
        {
            return SEC_E_INVALID_TOKEN;
        }
    }

    if (PlainSize > SCHAN_MAX_PLAINTEXT || (PlainSize && !Plain))
        return SEC_E_ENCRYPT_FAILURE;

    /* A due TLS 1.3 KeyUpdate rides in the trailer room after the data record */
    KeyUpdate = SchanTls13KeyUpdateDue(Ctx);
    Needed = SchanRecordOverhead(&Ctx->Write, PlainSize) + PlainSize;
    if (KeyUpdate)
        Needed += SchanTls13KeyUpdateSize();
    if (Needed > Capacity || !Pick.Header->pvBuffer)
        return SEC_E_ENCRYPT_FAILURE;

    Status = SchanSealRecord(&Ctx->Write, Type, Ctx->Version, Plain, PlainSize, &Record);
    if (Status == SEC_E_OK && KeyUpdate)
        Status = SchanTls13SealKeyUpdate(Ctx, &Record);
    if (Status != SEC_E_OK || Record.Length > Capacity)
    {
        SchanBufFree(&Record);
        return SEC_E_ENCRYPT_FAILURE;
    }

    SchanScatterRecord(&Pick, Record.Data, Record.Length);
    SchanBufFree(&Record);
    return SEC_E_OK;
}

static
BOOLEAN
SchanPickOpenBuffers(
    _In_ PSecBufferDesc Message,
    _Out_ PSCHAN_OPEN_BUFFERS Pick)
{
    ULONG i, Empty = 0;
    PSecBuffer Buffer;

    ZeroMemory(Pick, sizeof(*Pick));

    for (i = 0; i < Message->cBuffers; i++)
    {
        Buffer = &Message->pBuffers[i];
        if (Buffer->BufferType == SECBUFFER_DATA)
            Pick->Data = Buffer;
        else if (Buffer->BufferType == SECBUFFER_ALERT)
            Pick->Alert = Buffer;
        else if (Buffer->BufferType == SECBUFFER_EMPTY && Empty < ARRAYSIZE(Pick->Empty))
            Pick->Empty[Empty++] = Buffer;
    }

    return Pick->Data && Empty == ARRAYSIZE(Pick->Empty);
}

/* Seals a fatal alert into the caller supplied alert buffer when a full record surely fits */
static
VOID
SchanReportOpenAlert(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSecBuffer AlertBuffer,
    _In_ UCHAR Alert)
{
    SCHAN_BUF Record = { 0 };
    BYTE Body[2];
    ULONG Room = AlertBuffer->cbBuffer;
    ULONG Header, Trailer;

    AlertBuffer->cbBuffer = 0;
    if (!Alert || !AlertBuffer->pvBuffer || !Ctx->Suite)
        return;

    SchanStreamOverhead(Ctx->Suite, &Header, &Trailer);
    if (Room < Header + Trailer + sizeof(Body))
        return;

    Body[0] = TLS_ALERT_LEVEL_FATAL;
    Body[1] = Alert;
    if (SchanSealRecord(&Ctx->Write, TLS_CONTENT_ALERT, Ctx->Version, Body, sizeof(Body), &Record) == SEC_E_OK)
    {
        AlertBuffer->cbBuffer = min(Room, (ULONG)Record.Length);
        CopyMemory(AlertBuffer->pvBuffer, Record.Data, AlertBuffer->cbBuffer);
    }
    SchanBufFree(&Record);
}

static
SECURITY_STATUS
SchanOpenAlertRecord(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Plain,
    _In_ SIZE_T Size,
    _Out_ PUCHAR Alert)
{
    SECURITY_STATUS Status;

    *Alert = 0;
    if (Size != 2)
    {
        *Alert = TLS1_ALERT_DECODE_ERROR;
        return SEC_E_ILLEGAL_MESSAGE;
    }

    Status = SchanAlertToStatus(Plain[0], Plain[1]);
    if (Plain[0] == TLS_ALERT_LEVEL_FATAL)
    {
        Ctx->State = SchanStateFailed;
        return Status;
    }

    if (Status == SEC_I_CONTEXT_EXPIRED)
    {
        Ctx->State = SchanStateClosed;
        return Status;
    }

    Ctx->Warnings++;
    if (Ctx->Warnings > SCHAN_MAX_WARNINGS)
        return SEC_I_CONTEXT_EXPIRED;
    return Status;
}

/*
 * TLS 1.3 records all arrive as application data. A handshake record is kept
 * for the next InitializeSecurityContext call and reported as a renegotiation.
 */
static
SECURITY_STATUS
SchanUnsealRecord13(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_updates_bytes_(RecordSize) PBYTE Input,
    _In_ SIZE_T RecordSize,
    _Out_ PBYTE *Plain,
    _Out_ PSIZE_T PlainSize,
    _Out_ PUCHAR Alert)
{
    SECURITY_STATUS Status;
    UCHAR Inner;
    SIZE_T Size;

    *Plain = NULL;
    *PlainSize = 0;

    if (Input[0] != TLS_CONTENT_APPDATA)
    {
        *Alert = TLS1_ALERT_UNEXPECTED_MESSAGE;
        return SEC_E_INVALID_TOKEN;
    }

    Status = SchanOpenRecord(&Ctx->Read, Input, RecordSize, &Inner, Plain, &Size, Alert);
    if (Status != SEC_E_OK)
    {
        if (*Alert == TLS1_ALERT_BAD_RECORD_MAC)
            return SEC_E_DECRYPT_FAILURE;
        return SEC_E_INVALID_TOKEN;
    }

    switch (Inner)
    {
        case TLS_CONTENT_APPDATA:
            Ctx->Warnings = 0;
            *PlainSize = Size;
            return SEC_E_OK;

        case TLS_CONTENT_ALERT:
            return SchanOpenAlertRecord(Ctx, *Plain, Size, Alert);

        case TLS_CONTENT_HANDSHAKE:
            if (!Size || ((*Plain)[0] != TLS_HS_KEY_UPDATE && (*Plain)[0] != TLS_HS_NEW_TICKET &&
                          (*Plain)[0] != TLS_HS_CERTIFICATE && (*Plain)[0] != TLS_HS_CERT_REQUEST))
            {
                break;
            }

            SchanBufFree(&Ctx->PostPlain);
            if (!SchanBufAppend(&Ctx->PostPlain, *Plain, Size))
            {
                *Alert = TLS1_ALERT_INTERNAL_ERROR;
                return SEC_E_INSUFFICIENT_MEMORY;
            }
            Ctx->PostRecordSize = RecordSize;

            /* Leave the record marked as an opened handshake record, as Windows does */
            Input[0] = TLS_CONTENT_HANDSHAKE;
            Input[RecordSize - 2] = (BYTE)Size;
            Input[RecordSize - 1] = (BYTE)(Size >> 8);
            *Plain = NULL;
            return SEC_I_RENEGOTIATE;

        default:
            break;
    }

    *Alert = TLS1_ALERT_UNEXPECTED_MESSAGE;
    return SEC_E_INVALID_TOKEN;
}

static
SECURITY_STATUS
SchanUnsealStream(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSecBufferDesc Message)
{
    SCHAN_OPEN_BUFFERS Pick;
    PBYTE Input, Plain = NULL;
    ULONG InputSize;
    SIZE_T HeaderSize, RecordSize = 0, PlainSize = 0, Needed = 0;
    UCHAR Alert = 0;
    UCHAR Type, Inner;
    SECURITY_STATUS Status;

    if (!SchanPickOpenBuffers(Message, &Pick) || !Pick.Data->pvBuffer)
        return SEC_E_INVALID_TOKEN;

    Input = Pick.Data->pvBuffer;
    InputSize = Pick.Data->cbBuffer;
    HeaderSize = SchanRecordHeaderSize(Ctx->Read.Active ? Ctx->Read.Suite : NULL);

    if (InputSize < HeaderSize)
    {
        Needed = HeaderSize;
        Status = SEC_E_INCOMPLETE_MESSAGE;
    }
    else if (Input[1] != 3)
    {
        Alert = TLS1_ALERT_DECODE_ERROR;
        Status = SEC_E_INVALID_TOKEN;
    }
    else
    {
        RecordSize = SCHAN_RECORD_HEADER + (((SIZE_T)Input[3] << 8) | Input[4]);
        if (RecordSize < HeaderSize)
        {
            Alert = TLS1_ALERT_DECODE_ERROR;
            Status = SEC_E_INVALID_TOKEN;
        }
        else if (InputSize < RecordSize)
        {
            Needed = RecordSize;
            Status = SEC_E_INCOMPLETE_MESSAGE;
        }
        else if (Ctx->Read.Tls13)
        {
            Status = SchanUnsealRecord13(Ctx, Input, RecordSize, &Plain, &PlainSize, &Alert);
            if (Status == SEC_I_RENEGOTIATE)
                RecordSize = 0;
        }
        else
        {
            Type = Input[0];
            switch (Type)
            {
                case TLS_CONTENT_APPDATA:
                    Ctx->Warnings = 0;
                    Status = SchanOpenRecord(&Ctx->Read, Input, RecordSize, &Inner, &Plain, &PlainSize, &Alert);
                    if (Status != SEC_E_OK && Status != SEC_E_INCOMPLETE_MESSAGE)
                        Status = SEC_E_DECRYPT_FAILURE;
                    break;

                case TLS_CONTENT_ALERT:
                    Status = SchanOpenRecord(&Ctx->Read, Input, RecordSize, &Inner, &Plain, &PlainSize, &Alert);
                    if (Status != SEC_E_OK)
                    {
                        Alert = TLS1_ALERT_BAD_RECORD_MAC;
                        Status = SEC_E_DECRYPT_FAILURE;
                        break;
                    }
                    Status = SchanOpenAlertRecord(Ctx, Plain, PlainSize, &Alert);
                    PlainSize = 0;
                    break;

                /* The record stays in the input for the next handshake call */
                case TLS_CONTENT_HANDSHAKE:
                    RecordSize = 0;
                    Status = SEC_I_RENEGOTIATE;
                    break;

                default:
                    Alert = TLS1_ALERT_UNEXPECTED_MESSAGE;
                    Status = SEC_E_INVALID_TOKEN;
                    break;
            }
        }
    }

    if (Status == SEC_E_INCOMPLETE_MESSAGE)
    {
        Pick.Empty[0]->BufferType = SECBUFFER_MISSING;
        Pick.Empty[0]->cbBuffer = (ULONG)(Needed - InputSize);
        Pick.Data->BufferType = SECBUFFER_MISSING;
        Pick.Data->cbBuffer = (ULONG)(Needed - InputSize);
    }
    else if (Status == SEC_E_OK || Status == SEC_I_RENEGOTIATE)
    {
        if (RecordSize < InputSize)
        {
            Pick.Empty[2]->BufferType = SECBUFFER_EXTRA;
            Pick.Empty[2]->pvBuffer = Input + RecordSize;
            Pick.Empty[2]->cbBuffer = (ULONG)(InputSize - RecordSize);
        }

        if (!Plain)
            Plain = Input + HeaderSize;

        Pick.Data->BufferType = SECBUFFER_STREAM_HEADER;
        Pick.Data->cbBuffer = (ULONG)HeaderSize;
        Pick.Empty[0]->BufferType = SECBUFFER_DATA;
        Pick.Empty[0]->pvBuffer = Plain;
        Pick.Empty[0]->cbBuffer = (ULONG)PlainSize;
        Pick.Empty[1]->BufferType = SECBUFFER_STREAM_TRAILER;
        Pick.Empty[1]->pvBuffer = Plain + PlainSize;
        Pick.Empty[1]->cbBuffer = (RecordSize > HeaderSize + PlainSize) ?
                                  (ULONG)(RecordSize - HeaderSize - PlainSize) : 0;
    }

    if (Pick.Alert)
        SchanReportOpenAlert(Ctx, Pick.Alert, Alert);

    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanEncryptMessage(
    _In_ PCtxtHandle Context,
    _In_ ULONG Qop,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber)
{
    PSCHAN_CTX Ctx;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(SequenceNumber);

    if (!Message || !Message->pBuffers)
        return SEC_E_INVALID_TOKEN;

    Ctx = (PSCHAN_CTX)SchanHandleReference(Context, SCHAN_HANDLE_CTX);
    if (!Ctx)
        return SEC_E_INVALID_HANDLE;

    EnterCriticalSection(&Ctx->Lock);
    if (Ctx->State != SchanStateConnected || !Ctx->Write.Active)
        Status = SEC_E_CONTEXT_EXPIRED;
    else
        Status = SchanSealStream(Ctx, Qop, Message);
    LeaveCriticalSection(&Ctx->Lock);

    SchanObjectRelease(&Ctx->Header);
    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanDecryptMessage(
    _In_ PCtxtHandle Context,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber,
    _Out_opt_ PULONG Qop)
{
    PSCHAN_CTX Ctx;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(SequenceNumber);

    if (Qop)
        *Qop = 0;
    if (!Message || !Message->pBuffers)
        return SEC_E_INVALID_TOKEN;

    Ctx = (PSCHAN_CTX)SchanHandleReference(Context, SCHAN_HANDLE_CTX);
    if (!Ctx)
        return SEC_E_INVALID_HANDLE;

    EnterCriticalSection(&Ctx->Lock);
    /* Reading stays possible after a local close_notify so the peer one can arrive */
    if ((Ctx->State != SchanStateConnected && Ctx->State != SchanStateClosed) || !Ctx->Read.Active)
        Status = SEC_E_CONTEXT_EXPIRED;
    else
        Status = SchanUnsealStream(Ctx, Message);
    LeaveCriticalSection(&Ctx->Lock);

    SchanObjectRelease(&Ctx->Header);
    return Status;
}
