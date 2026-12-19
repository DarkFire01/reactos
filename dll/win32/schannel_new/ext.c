/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Application protocol negotiation and certificate status requests
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

#define SCHAN_ALERT_NO_APP_PROTOCOL 120
#define SCHAN_STATUS_TYPE_OCSP      1
#define SCHAN_LIST_HEADER           (FIELD_OFFSET(SEC_APPLICATION_PROTOCOL_LIST, ProtocolList))

/* Checks a wire format protocol name list, Single asks for exactly one name */
static
BOOLEAN
SchanAlpnListValid(
    _In_reads_bytes_(Size) PCBYTE List,
    _In_ SIZE_T Size,
    _In_ BOOLEAN Single)
{
    SIZE_T Offset = 0;

    if (Size < 2 || Size > 0xFFFD)
        return FALSE;
    if (Single && (SIZE_T)List[0] + 1 != Size)
        return FALSE;

    while (Offset < Size)
    {
        if (!List[Offset] || Offset + 1 + List[Offset] > Size)
            return FALSE;
        Offset += 1 + List[Offset];
    }
    return TRUE;
}

static
BOOLEAN
SchanAlpnListHas(
    _In_reads_bytes_(Size) PCBYTE List,
    _In_ SIZE_T Size,
    _In_reads_bytes_(1 + Name[0]) PCBYTE Name)
{
    SIZE_T Offset = 0;

    while (Offset < Size)
    {
        if (List[Offset] == Name[0] && RtlEqualMemory(List + Offset + 1, Name + 1, Name[0]))
            return TRUE;
        Offset += 1 + List[Offset];
    }
    return FALSE;
}

/* SECBUFFER_APPLICATION_PROTOCOLS from InitializeSecurityContext or AcceptSecurityContext */
SECURITY_STATUS
SchanSetAppProtocols(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSecBuffer Buffer)
{
    PSEC_APPLICATION_PROTOCOLS Protocols = Buffer->pvBuffer;
    PSEC_APPLICATION_PROTOCOL_LIST List, Alpn = NULL;
    SIZE_T Offset, End, Step;
    PBYTE Copy;

    if (Buffer->cbBuffer < 12 || !Protocols || Protocols->ProtocolListsSize < 8 ||
        Protocols->ProtocolListsSize > Buffer->cbBuffer - sizeof(ULONG))
    {
        return SEC_E_ILLEGAL_MESSAGE;
    }

    /* Each list starts on an 8 byte boundary */
    End = sizeof(ULONG) + Protocols->ProtocolListsSize;
    for (Offset = sizeof(ULONG); Offset + SCHAN_LIST_HEADER <= End; Offset += Step)
    {
        List = (PSEC_APPLICATION_PROTOCOL_LIST)((PBYTE)Protocols + Offset);
        if (SCHAN_LIST_HEADER + List->ProtocolListSize > End - Offset)
            return SEC_E_ILLEGAL_MESSAGE;
        Step = (SCHAN_LIST_HEADER + List->ProtocolListSize + 7) & ~7;

        if (List->ProtoNegoExt != SecApplicationProtocolNegotiationExt_ALPN)
            continue;
        if (Alpn || !SchanAlpnListValid(List->ProtocolList, List->ProtocolListSize, FALSE))
            return SEC_E_ILLEGAL_MESSAGE;
        Alpn = List;
    }

    Copy = NULL;
    if (Alpn)
    {
        Copy = SchanAlloc(Alpn->ProtocolListSize);
        if (!Copy)
            return SEC_E_INSUFFICIENT_MEMORY;
        CopyMemory(Copy, Alpn->ProtocolList, Alpn->ProtocolListSize);
    }

    SchanFree(Ctx->AlpnList);
    Ctx->AlpnList = Copy;
    Ctx->AlpnListSize = Alpn ? Alpn->ProtocolListSize : 0;
    return SEC_E_OK;
}

/* Client offer in ClientHello */
BOOLEAN
SchanPutAlpnOffer(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    SIZE_T Inner;
    BOOLEAN Ok;

    if (!Ctx->AlpnListSize)
        return TRUE;

    Inner = SchanBeginExtension(Msg, TLS_EXT_ALPN);
    Ok = SchanBufPut16(Msg, Ctx->AlpnListSize) && SchanBufAppend(Msg, Ctx->AlpnList, Ctx->AlpnListSize);
    SchanEndExtension(Msg, Inner);
    return Ok;
}

static
VOID
SchanAlpnRemember(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(1 + Name[0]) PCBYTE Name)
{
    Ctx->AlpnSelectedSize = Name[0];
    CopyMemory(Ctx->AlpnSelected, Name + 1, Name[0]);
    Ctx->AlpnNegotiated = TRUE;
}

/* The server picked one name, it has to be one the client offered */
SECURITY_STATUS
SchanClientTakeAlpn(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_READER Ext)
{
    SCHAN_READER List;

    if (!Ctx->AlpnListSize)
        return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
    if (!SchanReadVector(Ext, 2, &List) || Ext->Left || !SchanAlpnListValid(List.Ptr, List.Left, TRUE))
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    if (!SchanAlpnListHas(Ctx->AlpnList, Ctx->AlpnListSize, List.Ptr))
        return SchanFail(Ctx, SCHAN_ALERT_NO_APP_PROTOCOL, SEC_E_APPLICATION_PROTOCOL_MISMATCH);

    SchanAlpnRemember(Ctx, List.Ptr);
    return SEC_E_OK;
}

/* Server choice: its own order wins among the names the client offered */
SECURITY_STATUS
SchanServerPickAlpn(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_READER Ext)
{
    SCHAN_READER List;
    SIZE_T Offset = 0;

    if (!SchanReadVector(Ext, 2, &List) || Ext->Left || !SchanAlpnListValid(List.Ptr, List.Left, FALSE))
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    if (!Ctx->AlpnListSize)
        return SEC_E_OK;

    while (Offset < Ctx->AlpnListSize)
    {
        if (SchanAlpnListHas(List.Ptr, List.Left, Ctx->AlpnList + Offset))
        {
            SchanAlpnRemember(Ctx, Ctx->AlpnList + Offset);
            return SEC_E_OK;
        }
        Offset += 1 + Ctx->AlpnList[Offset];
    }
    return SchanFail(Ctx, SCHAN_ALERT_NO_APP_PROTOCOL, SEC_E_APPLICATION_PROTOCOL_MISMATCH);
}

/* Server answer in ServerHello or EncryptedExtensions */
BOOLEAN
SchanPutAlpnChoice(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    SIZE_T Inner;
    BOOLEAN Ok;

    if (!Ctx->Server || !Ctx->AlpnNegotiated)
        return TRUE;

    Inner = SchanBeginExtension(Msg, TLS_EXT_ALPN);
    Ok = SchanBufPut16(Msg, Ctx->AlpnSelectedSize + 1) && SchanBufPut8(Msg, Ctx->AlpnSelectedSize) &&
         SchanBufAppend(Msg, Ctx->AlpnSelected, Ctx->AlpnSelectedSize);
    SchanEndExtension(Msg, Inner);
    return Ok;
}

VOID
SchanQueryAppProtocol(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PSecPkgContext_ApplicationProtocol Info)
{
    ZeroMemory(Info, sizeof(*Info));
    if (!Ctx->AlpnNegotiated)
        return;

    Info->ProtoNegoStatus = SecApplicationProtocolNegotiationStatus_Success;
    Info->ProtoNegoExt = SecApplicationProtocolNegotiationExt_ALPN;
    Info->ProtocolIdSize = Ctx->AlpnSelectedSize;
    CopyMemory(Info->ProtocolId, Ctx->AlpnSelected, Ctx->AlpnSelectedSize);
}

/* OCSP stapling is requested only when the credential asks for revocation checks */
BOOLEAN
SchanWantsStatus(
    _In_ PSCHAN_CTX Ctx)
{
    return (Ctx->Cred->Flags & (SCH_CRED_REVOCATION_CHECK_CHAIN_END_CERT | SCH_CRED_REVOCATION_CHECK_CHAIN |
                                SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT)) != 0;
}

BOOLEAN
SchanPutStatusRequest(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    SIZE_T Inner;
    BOOLEAN Ok;

    if (!SchanWantsStatus(Ctx))
        return TRUE;

    /* OCSP with no responder ids and no request extensions */
    Inner = SchanBeginExtension(Msg, TLS_EXT_STATUS_REQUEST);
    Ok = SchanBufPut8(Msg, SCHAN_STATUS_TYPE_OCSP) && SchanBufPut16(Msg, 0) && SchanBufPut16(Msg, 0);
    SchanEndExtension(Msg, Inner);
    return Ok;
}

/* CertificateStatus body: status type and a 24 bit OCSP response */
SECURITY_STATUS
SchanTakeOcspResponse(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_READER Reader)
{
    SCHAN_READER Response;
    ULONG Type;

    if (!SchanRead8(Reader, &Type) || Type != SCHAN_STATUS_TYPE_OCSP ||
        !SchanReadVector(Reader, 3, &Response) || !Response.Left || Reader->Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }

    SchanBufFree(&Ctx->OcspResponse);
    if (!SchanBufAppend(&Ctx->OcspResponse, Response.Ptr, Response.Left))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    return SEC_E_OK;
}
