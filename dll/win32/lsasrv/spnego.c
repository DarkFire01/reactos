/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Negotiate security package (SPNEGO, RFC 4178 and MS-SPNG)
 */

#define LSASRV_SECURITY_PACKAGES
#include "lsasrv.h"
#include "sspmgr.h"

/* NegTokenResp negState values */
#define NEG_STATE_ACCEPT_COMPLETED  0
#define NEG_STATE_ACCEPT_INCOMPLETE 1
#define NEG_STATE_REJECT            2
#define NEG_STATE_REQUEST_MIC       3
#define NEG_STATE_ABSENT            0xFF

/* Context flags */
#define NEG_FLAG_MIC_SENT       0x0400
#define NEG_FLAG_MIC_REQUIRED   0x2000
#define NEG_FLAG_MIC_VERIFIED   0x4000

#define NEG_MAX_TOKEN           48256

typedef struct _NEG_CREDENTIAL
{
    PLSAP_SECURITY_PACKAGE Mech;
    LSA_SEC_HANDLE MechCredential;
    ULONG CredentialUse;
    PLSAP_SECURITY_PACKAGE KrbMech;
    LSA_SEC_HANDLE KrbCredential;
} NEG_CREDENTIAL, *PNEG_CREDENTIAL;

typedef struct _NEG_CONTEXT
{
    BOOLEAN Server;
    BOOLEAN Detach;
    BOOLEAN MechDone;
    BOOLEAN FirstReplySent;
    ULONG Flags;
    PLSAP_SECURITY_PACKAGE Mech;
    LSA_SEC_HANDLE MechCredential;
    LSA_SEC_HANDLE MechContext;
    PUCHAR MechList;
    ULONG MechListLength;
    ULONG LastAttributes;
    TimeStamp Expiry;
    PLSAP_SECURITY_PACKAGE KrbMech;
    LSA_SEC_HANDLE KrbCredential;
    PLSAP_SECURITY_PACKAGE NtlmMech;
    LSA_SEC_HANDLE NtlmCredential;
    const UCHAR *MechOid;
    ULONG MechOidLength;
} NEG_CONTEXT, *PNEG_CONTEXT;

typedef struct _NEG_DER
{
    const UCHAR *Data;
    ULONG Length;
} NEG_DER, *PNEG_DER;

/* Parsed NegTokenInit or NegTokenResp */
typedef struct _NEG_TOKEN
{
    BOOLEAN IsInit;
    UCHAR NegState;
    NEG_DER MechTypes;
    NEG_DER SupportedMech;
    NEG_DER MechToken;
    NEG_DER MechListMic;
} NEG_TOKEN, *PNEG_TOKEN;

static const UCHAR NegpSpnegoOid[] = {0x2B, 0x06, 0x01, 0x05, 0x05, 0x02};
static const UCHAR NegpNtlmOid[] = {0x2B, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0A};
static const UCHAR NegpNtlmSignature[] = {'N', 'T', 'L', 'M', 'S', 'S', 'P', 0};

/* Kerberos as Windows lists it (1.2.840.48018.1.2.2) and per RFC 4121 */
static const UCHAR NegpMsKrbOid[] = {0x2A, 0x86, 0x48, 0x82, 0xF7, 0x12, 0x01, 0x02, 0x02};
static const UCHAR NegpKrbOid[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x12, 0x01, 0x02, 0x02};

/* mechTypes a client offers when Kerberos is usable */
static const UCHAR NegpKrbMechList[] =
{
    0x30, 0x22,
    0x06, 0x09, 0x2A, 0x86, 0x48, 0x82, 0xF7, 0x12, 0x01, 0x02, 0x02,
    0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x12, 0x01, 0x02, 0x02,
    0x06, 0x0A, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0A,
};
static const CHAR NegpHintName[] = "not_defined_in_RFC4178@please_ignore";

static ULONG_PTR NegPackageId;


/* DER ***********************************************************************/

static
BOOLEAN
NegpDerRead(
    _Inout_ PNEG_DER Input,
    _Out_ PUCHAR Tag,
    _Out_ PNEG_DER Value)
{
    ULONG Length;
    ULONG Count;
    ULONG Used = 2;

    if (Input->Length < 2)
        return FALSE;

    *Tag = Input->Data[0];
    Length = Input->Data[1];

    if (Length & 0x80)
    {
        Count = Length & 0x7F;
        if (Count == 0 || Count > 3 || Input->Length < 2 + Count)
            return FALSE;

        Length = 0;
        while (Count--)
            Length = (Length << 8) | Input->Data[Used++];
    }

    if (Length > Input->Length - Used)
        return FALSE;

    Value->Data = Input->Data + Used;
    Value->Length = Length;

    Input->Data += Used + Length;
    Input->Length -= Used + Length;
    return TRUE;
}


static
ULONG
NegpDerSize(
    _In_ ULONG Length)
{
    if (Length < 0x80)
        return 2 + Length;
    if (Length < 0x100)
        return 3 + Length;
    if (Length < 0x10000)
        return 4 + Length;
    return 5 + Length;
}


static
PUCHAR
NegpDerHeader(
    _Out_ PUCHAR Out,
    _In_ UCHAR Tag,
    _In_ ULONG Length)
{
    *Out++ = Tag;

    if (Length < 0x80)
    {
        *Out++ = (UCHAR)Length;
    }
    else if (Length < 0x100)
    {
        *Out++ = 0x81;
        *Out++ = (UCHAR)Length;
    }
    else if (Length < 0x10000)
    {
        *Out++ = 0x82;
        *Out++ = (UCHAR)(Length >> 8);
        *Out++ = (UCHAR)Length;
    }
    else
    {
        *Out++ = 0x83;
        *Out++ = (UCHAR)(Length >> 16);
        *Out++ = (UCHAR)(Length >> 8);
        *Out++ = (UCHAR)Length;
    }

    return Out;
}


static
PUCHAR
NegpDerWrite(
    _Out_ PUCHAR Out,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    Out = NegpDerHeader(Out, Tag, Length);
    RtlCopyMemory(Out, Data, Length);
    return Out + Length;
}


static
BOOLEAN
NegpParseInit(
    _In_ NEG_DER Body,
    _Out_ PNEG_TOKEN Token)
{
    NEG_DER Sequence;
    NEG_DER Field;
    UCHAR Tag;

    if (!NegpDerRead(&Body, &Tag, &Sequence) || Tag != 0x30)
        return FALSE;

    while (Sequence.Length != 0)
    {
        if (!NegpDerRead(&Sequence, &Tag, &Field))
            return FALSE;

        switch (Tag)
        {
            case 0xA0:
                /* The MIC covers the SEQUENCE OF MechType as sent */
                if (Field.Length == 0 || Field.Data[0] != 0x30)
                    return FALSE;
                Token->MechTypes = Field;
                break;

            case 0xA2:
                if (!NegpDerRead(&Field, &Tag, &Token->MechToken) || Tag != 0x04)
                    return FALSE;
                break;

            case 0xA3:
                if (!NegpDerRead(&Field, &Tag, &Token->MechListMic) || Tag != 0x04)
                    return FALSE;
                break;

            default:
                break;
        }
    }

    return (Token->MechTypes.Data != NULL);
}


static
BOOLEAN
NegpParseResp(
    _In_ NEG_DER Body,
    _Out_ PNEG_TOKEN Token)
{
    NEG_DER Sequence;
    NEG_DER Field;
    NEG_DER Value;
    UCHAR Tag;

    if (!NegpDerRead(&Body, &Tag, &Sequence) || Tag != 0x30)
        return FALSE;

    while (Sequence.Length != 0)
    {
        if (!NegpDerRead(&Sequence, &Tag, &Field))
            return FALSE;

        switch (Tag)
        {
            case 0xA0:
                if (!NegpDerRead(&Field, &Tag, &Value) || Tag != 0x0A || Value.Length != 1)
                    return FALSE;
                Token->NegState = Value.Data[0];
                break;

            case 0xA1:
                if (!NegpDerRead(&Field, &Tag, &Token->SupportedMech) || Tag != 0x06)
                    return FALSE;
                break;

            case 0xA2:
                if (!NegpDerRead(&Field, &Tag, &Token->MechToken) || Tag != 0x04)
                    return FALSE;
                break;

            case 0xA3:
                if (!NegpDerRead(&Field, &Tag, &Token->MechListMic) || Tag != 0x04)
                    return FALSE;
                break;

            default:
                break;
        }
    }

    return TRUE;
}


/* Accepts a GSS framed or bare NegotiationToken */
static
BOOLEAN
NegpParseToken(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_ PNEG_TOKEN Token)
{
    NEG_DER Input = {Data, Length};
    NEG_DER Outer;
    NEG_DER Oid;
    NEG_DER Body;
    UCHAR Tag;

    RtlZeroMemory(Token, sizeof(*Token));
    Token->NegState = NEG_STATE_ABSENT;

    if (Length == 0)
        return FALSE;

    if (Data[0] == 0x60)
    {
        if (!NegpDerRead(&Input, &Tag, &Outer))
            return FALSE;
        if (!NegpDerRead(&Outer, &Tag, &Oid) || Tag != 0x06 ||
            Oid.Length != sizeof(NegpSpnegoOid) ||
            RtlCompareMemory(Oid.Data, NegpSpnegoOid, sizeof(NegpSpnegoOid)) != sizeof(NegpSpnegoOid))
        {
            return FALSE;
        }
        Input = Outer;
    }

    if (!NegpDerRead(&Input, &Tag, &Body))
        return FALSE;

    if (Tag == 0xA0)
    {
        Token->IsInit = TRUE;
        return NegpParseInit(Body, Token);
    }

    if (Tag == 0xA1)
        return NegpParseResp(Body, Token);

    return FALSE;
}


/* Tells whether a mechTypes list offers NTLM, and whether it comes first */
static
BOOLEAN
NegpFindNtlm(
    _In_ NEG_DER MechTypes,
    _Out_ PBOOLEAN First)
{
    NEG_DER List;
    NEG_DER Oid;
    UCHAR Tag;
    ULONG Index = 0;

    *First = FALSE;

    if (!NegpDerRead(&MechTypes, &Tag, &List) || Tag != 0x30)
        return FALSE;

    while (List.Length != 0)
    {
        if (!NegpDerRead(&List, &Tag, &Oid) || Tag != 0x06)
            return FALSE;

        if (Oid.Length == sizeof(NegpNtlmOid) &&
            RtlCompareMemory(Oid.Data, NegpNtlmOid, sizeof(NegpNtlmOid)) == sizeof(NegpNtlmOid))
        {
            *First = (Index == 0);
            return TRUE;
        }

        Index++;
    }

    return FALSE;
}


static
PUCHAR
NegpBuildRespOid(
    _In_ UCHAR NegState,
    _In_reads_bytes_opt_(MechOidLength) const UCHAR *MechOid,
    _In_ ULONG MechOidLength,
    _In_reads_bytes_opt_(TokenLength) const VOID *ResponseToken,
    _In_ ULONG TokenLength,
    _In_reads_bytes_opt_(MicLength) const VOID *Mic,
    _In_ ULONG MicLength,
    _Out_ PULONG Length)
{
    ULONG Inner = 0;
    ULONG Total;
    PUCHAR Buffer;
    PUCHAR Out;

    if (NegState != NEG_STATE_ABSENT)
        Inner += NegpDerSize(3);
    if (MechOid != NULL)
        Inner += NegpDerSize(NegpDerSize(MechOidLength));
    if (ResponseToken != NULL && TokenLength != 0)
        Inner += NegpDerSize(NegpDerSize(TokenLength));
    if (Mic != NULL && MicLength != 0)
        Inner += NegpDerSize(NegpDerSize(MicLength));

    Total = NegpDerSize(NegpDerSize(Inner));
    Buffer = LsapSecpkgFunctions.AllocateLsaHeap(Total);
    if (Buffer == NULL)
        return NULL;

    Out = NegpDerHeader(Buffer, 0xA1, NegpDerSize(Inner));
    Out = NegpDerHeader(Out, 0x30, Inner);

    if (NegState != NEG_STATE_ABSENT)
    {
        Out = NegpDerHeader(Out, 0xA0, 3);
        Out = NegpDerWrite(Out, 0x0A, &NegState, 1);
    }

    if (MechOid != NULL)
    {
        Out = NegpDerHeader(Out, 0xA1, NegpDerSize(MechOidLength));
        Out = NegpDerWrite(Out, 0x06, MechOid, MechOidLength);
    }

    if (ResponseToken != NULL && TokenLength != 0)
    {
        Out = NegpDerHeader(Out, 0xA2, NegpDerSize(TokenLength));
        Out = NegpDerWrite(Out, 0x04, ResponseToken, TokenLength);
    }

    if (Mic != NULL && MicLength != 0)
    {
        Out = NegpDerHeader(Out, 0xA3, NegpDerSize(MicLength));
        Out = NegpDerWrite(Out, 0x04, Mic, MicLength);
    }

    ASSERT((ULONG)(Out - Buffer) == Total);
    *Length = Total;
    return Buffer;
}


static
PUCHAR
NegpBuildResp(
    _In_ UCHAR NegState,
    _In_ BOOLEAN SupportedMech,
    _In_reads_bytes_opt_(TokenLength) const VOID *ResponseToken,
    _In_ ULONG TokenLength,
    _In_reads_bytes_opt_(MicLength) const VOID *Mic,
    _In_ ULONG MicLength,
    _Out_ PULONG Length)
{
    return NegpBuildRespOid(NegState,
                            SupportedMech ? NegpNtlmOid : NULL,
                            sizeof(NegpNtlmOid),
                            ResponseToken,
                            TokenLength,
                            Mic,
                            MicLength,
                            Length);
}


/*
 * Builds the GSS framed NegTokenInit with NTLM as the only mechanism.
 * A client puts its first mechanism token in it, a server that speaks
 * first sends the MS-SPNG hint instead.
 */
static
PUCHAR
NegpBuildInitList(
    _In_reads_bytes_(ListLength) const UCHAR *List,
    _In_ ULONG ListLength,
    _In_reads_bytes_opt_(TokenLength) const VOID *MechToken,
    _In_ ULONG TokenLength,
    _In_ BOOLEAN Hints,
    _Out_ PULONG Length)
{
    ULONG MechList = ListLength;
    ULONG HintSeq = NegpDerSize(NegpDerSize(sizeof(NegpHintName) - 1));
    ULONG Inner;
    ULONG Body;
    ULONG Total;
    PUCHAR Buffer;
    PUCHAR Out;

    Inner = NegpDerSize(MechList);
    if (MechToken != NULL && TokenLength != 0)
        Inner += NegpDerSize(NegpDerSize(TokenLength));
    if (Hints)
        Inner += NegpDerSize(NegpDerSize(HintSeq));

    Body = NegpDerSize(sizeof(NegpSpnegoOid)) + NegpDerSize(NegpDerSize(Inner));
    Total = NegpDerSize(Body);

    Buffer = LsapSecpkgFunctions.AllocateLsaHeap(Total);
    if (Buffer == NULL)
        return NULL;

    Out = NegpDerHeader(Buffer, 0x60, Body);
    Out = NegpDerWrite(Out, 0x06, NegpSpnegoOid, sizeof(NegpSpnegoOid));
    Out = NegpDerHeader(Out, 0xA0, NegpDerSize(Inner));
    Out = NegpDerHeader(Out, 0x30, Inner);

    Out = NegpDerHeader(Out, 0xA0, MechList);
    RtlCopyMemory(Out, List, ListLength);
    Out += ListLength;

    if (MechToken != NULL && TokenLength != 0)
    {
        Out = NegpDerHeader(Out, 0xA2, NegpDerSize(TokenLength));
        Out = NegpDerWrite(Out, 0x04, MechToken, TokenLength);
    }

    if (Hints)
    {
        Out = NegpDerHeader(Out, 0xA3, NegpDerSize(HintSeq));
        Out = NegpDerHeader(Out, 0x30, HintSeq);
        Out = NegpDerHeader(Out, 0xA0, NegpDerSize(sizeof(NegpHintName) - 1));
        Out = NegpDerWrite(Out, 0x1B, NegpHintName, sizeof(NegpHintName) - 1);
    }

    ASSERT((ULONG)(Out - Buffer) == Total);
    *Length = Total;
    return Buffer;
}


static
PUCHAR
NegpBuildInit(
    _In_reads_bytes_opt_(TokenLength) const VOID *MechToken,
    _In_ ULONG TokenLength,
    _In_ BOOLEAN Hints,
    _Out_ PULONG Length)
{
    static const UCHAR NtlmList[] = {0x30, 0x0C, 0x06, 0x0A, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0A};

    return NegpBuildInitList(NtlmList, sizeof(NtlmList), MechToken, TokenLength, Hints, Length);
}


/* Finds the first Kerberos OID in a mechTypes list, and whether it leads */
static
BOOLEAN
NegpFindKerberos(
    _In_ NEG_DER MechTypes,
    _Out_ const UCHAR **Oid,
    _Out_ PULONG OidLength,
    _Out_ PBOOLEAN First)
{
    NEG_DER List;
    NEG_DER Entry;
    UCHAR Tag;
    ULONG Index = 0;

    *First = FALSE;

    if (!NegpDerRead(&MechTypes, &Tag, &List) || Tag != 0x30)
        return FALSE;

    while (List.Length != 0)
    {
        if (!NegpDerRead(&List, &Tag, &Entry) || Tag != 0x06)
            return FALSE;

        if (Entry.Length == sizeof(NegpMsKrbOid) &&
            RtlCompareMemory(Entry.Data, NegpMsKrbOid, sizeof(NegpMsKrbOid)) == sizeof(NegpMsKrbOid))
        {
            *Oid = NegpMsKrbOid;
            *OidLength = sizeof(NegpMsKrbOid);
            *First = (Index == 0);
            return TRUE;
        }

        if (Entry.Length == sizeof(NegpKrbOid) &&
            RtlCompareMemory(Entry.Data, NegpKrbOid, sizeof(NegpKrbOid)) == sizeof(NegpKrbOid))
        {
            *Oid = NegpKrbOid;
            *OidLength = sizeof(NegpKrbOid);
            *First = (Index == 0);
            return TRUE;
        }

        Index++;
    }

    return FALSE;
}


/* HELPERS *******************************************************************/

static
PSecBuffer
NegpFindBuffer(
    _In_opt_ PSecBufferDesc Desc,
    _In_ ULONG Type)
{
    ULONG Index;

    if (Desc == NULL)
        return NULL;

    for (Index = 0; Index < Desc->cBuffers; Index++)
    {
        if ((Desc->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK) == Type)
            return &Desc->pBuffers[Index];
    }

    return NULL;
}


/* Hands a token built here to the caller's output buffer */
static
NTSTATUS
NegpReturnToken(
    _Inout_opt_ PSecBufferDesc Output,
    _In_ ULONG ContextRequirements,
    _In_opt_ __drv_freesMem(Mem) PUCHAR Token,
    _In_ ULONG Length)
{
    PSecBuffer Buffer = NegpFindBuffer(Output, SECBUFFER_TOKEN);

    if (Buffer == NULL)
    {
        if (Token != NULL)
            LsapSecpkgFunctions.FreeLsaHeap(Token);
        return (Length != 0) ? SEC_E_INVALID_TOKEN : STATUS_SUCCESS;
    }

    if (Token == NULL || Length == 0)
    {
        Buffer->cbBuffer = 0;
        if (Token != NULL)
            LsapSecpkgFunctions.FreeLsaHeap(Token);
        return STATUS_SUCCESS;
    }

    if (ContextRequirements & ISC_REQ_ALLOCATE_MEMORY)
    {
        Buffer->pvBuffer = Token;
        Buffer->cbBuffer = Length;
        return STATUS_SUCCESS;
    }

    if (Buffer->pvBuffer == NULL || Buffer->cbBuffer < Length)
    {
        LsapSecpkgFunctions.FreeLsaHeap(Token);
        return SEC_E_BUFFER_TOO_SMALL;
    }

    RtlCopyMemory(Buffer->pvBuffer, Token, Length);
    Buffer->cbBuffer = Length;
    LsapSecpkgFunctions.FreeLsaHeap(Token);
    return STATUS_SUCCESS;
}


static
BOOLEAN
NegpSaveMechList(
    _Inout_ PNEG_CONTEXT Context,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    Context->MechList = LsapSecpkgFunctions.AllocateLsaHeap(Length);
    if (Context->MechList == NULL)
        return FALSE;

    RtlCopyMemory(Context->MechList, Data, Length);
    Context->MechListLength = Length;
    return TRUE;
}


/*
 * Runs one step of the mechanism. The mechanism signs and checks the
 * mechListMIC itself through the SECBUFFER_MECHLIST buffers.
 */
static
NTSTATUS
NegpCallMech(
    _Inout_ PNEG_CONTEXT Context,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_opt_ PNEG_DER MechToken,
    _In_opt_ PNEG_DER ClientMic,
    _In_opt_ PSecBuffer ChannelBindings,
    _Out_ PSecBuffer TokenOut,
    _Out_ PSecBuffer MicOut,
    _Out_ PBOOLEAN Mapped,
    _Out_ PSecBuffer ContextData)
{
    SecBuffer InBuffers[4];
    SecBuffer OutBuffers[2];
    SecBufferDesc InDesc;
    SecBufferDesc OutDesc;
    LSA_SEC_HANDLE NewHandle = 0;
    ULONG Attributes = 0;
    ULONG Count = 0;
    ULONG Requirements;
    NTSTATUS Status;

    if (MechToken != NULL && MechToken->Length != 0)
    {
        InBuffers[Count].BufferType = SECBUFFER_TOKEN | SECBUFFER_READONLY;
        InBuffers[Count].cbBuffer = MechToken->Length;
        InBuffers[Count].pvBuffer = (PVOID)MechToken->Data;
        Count++;
    }

    InBuffers[Count].BufferType = SECBUFFER_MECHLIST;
    InBuffers[Count].cbBuffer = Context->MechListLength;
    InBuffers[Count].pvBuffer = Context->MechList;
    Count++;

    if (ClientMic != NULL && ClientMic->Length != 0)
    {
        InBuffers[Count].BufferType = SECBUFFER_MECHLIST_SIGNATURE;
        InBuffers[Count].cbBuffer = ClientMic->Length;
        InBuffers[Count].pvBuffer = (PVOID)ClientMic->Data;
        Count++;
    }

    if (ChannelBindings != NULL)
        InBuffers[Count++] = *ChannelBindings;

    InDesc.ulVersion = SECBUFFER_VERSION;
    InDesc.cBuffers = Count;
    InDesc.pBuffers = InBuffers;

    OutBuffers[0].BufferType = SECBUFFER_TOKEN;
    OutBuffers[0].cbBuffer = 0;
    OutBuffers[0].pvBuffer = NULL;
    OutBuffers[1].BufferType = SECBUFFER_MECHLIST_SIGNATURE;
    OutBuffers[1].cbBuffer = 0;
    OutBuffers[1].pvBuffer = NULL;

    OutDesc.ulVersion = SECBUFFER_VERSION;
    OutDesc.pBuffers = OutBuffers;
    OutDesc.cBuffers = (Context->Flags & (NEG_FLAG_MIC_SENT | NEG_FLAG_MIC_VERIFIED)) ? 1 : 2;

    /* Mechanism output always comes back in LSA heap */
    Requirements = ContextRequirements | ISC_REQ_ALLOCATE_MEMORY;

    if (Context->Server)
    {
        Status = Context->Mech->Table->AcceptLsaModeContext(Context->MechContext ? 0 : Context->MechCredential,
                                                            Context->MechContext,
                                                            &InDesc,
                                                            Requirements,
                                                            TargetDataRep,
                                                            &NewHandle,
                                                            &OutDesc,
                                                            &Attributes,
                                                            &Context->Expiry,
                                                            Mapped,
                                                            ContextData);
    }
    else
    {
        Status = Context->Mech->Table->InitLsaModeContext(Context->MechContext ? 0 : Context->MechCredential,
                                                          Context->MechContext,
                                                          TargetName,
                                                          Requirements,
                                                          TargetDataRep,
                                                          &InDesc,
                                                          &NewHandle,
                                                          &OutDesc,
                                                          &Attributes,
                                                          &Context->Expiry,
                                                          Mapped,
                                                          ContextData);
    }

    if (NewHandle != 0)
        Context->MechContext = NewHandle;

    /* The caller decides whether the token it returns was allocated */
    Attributes &= ~ISC_RET_ALLOCATED_MEMORY;
    if (ContextRequirements & ISC_REQ_ALLOCATE_MEMORY)
        Attributes |= ISC_RET_ALLOCATED_MEMORY;
    Context->LastAttributes = Attributes;

    *TokenOut = OutBuffers[0];
    if (OutDesc.cBuffers > 1)
        *MicOut = OutBuffers[1];
    else
        RtlZeroMemory(MicOut, sizeof(*MicOut));

    return Status;
}


static
VOID
NegpFreeMechOutput(
    _Inout_ PSecBuffer Buffer)
{
    if (Buffer->pvBuffer != NULL)
        LsapSecpkgFunctions.FreeLsaHeap(Buffer->pvBuffer);

    Buffer->pvBuffer = NULL;
    Buffer->cbBuffer = 0;
}


/* PACKAGE FUNCTIONS *********************************************************/

static
NTSTATUS
NTAPI
NegInitialize(
    _In_ ULONG_PTR PackageId,
    _In_ PSECPKG_PARAMETERS Parameters,
    _In_ PLSA_SECPKG_FUNCTION_TABLE FunctionTable)
{
    UNREFERENCED_PARAMETER(Parameters);
    UNREFERENCED_PARAMETER(FunctionTable);

    NegPackageId = PackageId;
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
NegShutdown(VOID)
{
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
NegGetInfo(
    _Out_ PSecPkgInfoW PackageInfo)
{
    PackageInfo->fCapabilities = SECPKG_FLAG_INTEGRITY | SECPKG_FLAG_PRIVACY |
                                 SECPKG_FLAG_CONNECTION | SECPKG_FLAG_MULTI_REQUIRED |
                                 SECPKG_FLAG_EXTENDED_ERROR | SECPKG_FLAG_IMPERSONATION |
                                 SECPKG_FLAG_ACCEPT_WIN32_NAME | SECPKG_FLAG_NEGOTIABLE |
                                 SECPKG_FLAG_GSS_COMPATIBLE | SECPKG_FLAG_LOGON |
                                 SECPKG_FLAG_RESTRICTED_TOKENS;
    PackageInfo->wVersion = 1;
    PackageInfo->wRPCID = RPC_C_AUTHN_GSS_NEGOTIATE;
    PackageInfo->cbMaxToken = NEG_MAX_TOKEN;
    PackageInfo->Name = NEG_PACKAGE_NAME;
    PackageInfo->Comment = L"Microsoft Package Negotiator";
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
NegAcquireCredentialsHandle(
    _In_opt_ PUNICODE_STRING PrincipalName,
    _In_ ULONG CredentialUseFlags,
    _In_opt_ PLUID LogonId,
    _In_opt_ PVOID AuthorizationData,
    _In_opt_ PVOID GetKeyFunction,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PLSA_SEC_HANDLE CredentialHandle,
    _Out_ PTimeStamp ExpirationTime)
{
    PNEG_CREDENTIAL Credential;
    PLSAP_SECURITY_PACKAGE Mech;
    NTSTATUS Status;

    *CredentialHandle = 0;

    Mech = LsapFindSecurityPackageByName(L"NTLM");
    if (Mech == NULL)
        return SEC_E_SECPKG_NOT_FOUND;

    Credential = LsapSecpkgFunctions.AllocateLsaHeap(sizeof(*Credential));
    if (Credential == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Credential->Mech = Mech;
    Credential->CredentialUse = CredentialUseFlags;

    Status = Mech->Table->SpAcquireCredentialsHandle(PrincipalName,
                                                     CredentialUseFlags,
                                                     LogonId,
                                                     AuthorizationData,
                                                     GetKeyFunction,
                                                     GetKeyArgument,
                                                     &Credential->MechCredential,
                                                     ExpirationTime);
    if (!NT_SUCCESS(Status))
    {
        LsapSecpkgFunctions.FreeLsaHeap(Credential);
        return Status;
    }

    /* Kerberos is preferred when it can get credentials too */
    Credential->KrbMech = LsapFindSecurityPackageByName(L"Kerberos");
    if (Credential->KrbMech != NULL)
    {
        TimeStamp KrbExpiry;

        if (!NT_SUCCESS(Credential->KrbMech->Table->SpAcquireCredentialsHandle(PrincipalName,
                                                                              CredentialUseFlags,
                                                                              LogonId,
                                                                              AuthorizationData,
                                                                              GetKeyFunction,
                                                                              GetKeyArgument,
                                                                              &Credential->KrbCredential,
                                                                              &KrbExpiry)))
        {
            Credential->KrbMech = NULL;
            Credential->KrbCredential = 0;
        }
    }

    *CredentialHandle = (LSA_SEC_HANDLE)Credential;
    return Status;
}


static
NTSTATUS
NTAPI
NegFreeCredentialsHandle(
    _In_ LSA_SEC_HANDLE CredentialHandle)
{
    PNEG_CREDENTIAL Credential = (PNEG_CREDENTIAL)CredentialHandle;

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    Credential->Mech->Table->FreeCredentialsHandle(Credential->MechCredential);
    if (Credential->KrbMech != NULL)
        Credential->KrbMech->Table->FreeCredentialsHandle(Credential->KrbCredential);
    LsapSecpkgFunctions.FreeLsaHeap(Credential);
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
NegQueryCredentialsAttributes(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ ULONG CredentialAttribute,
    _Inout_ PVOID Buffer)
{
    PNEG_CREDENTIAL Credential = (PNEG_CREDENTIAL)CredentialHandle;

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;
    if (Credential->Mech->Table->SpQueryCredentialsAttributes == NULL)
        return SEC_E_UNSUPPORTED_FUNCTION;

    return Credential->Mech->Table->SpQueryCredentialsAttributes(Credential->MechCredential,
                                                                 CredentialAttribute,
                                                                 Buffer);
}


static
PNEG_CONTEXT
NegpCreateContext(
    _In_ PNEG_CREDENTIAL Credential,
    _In_ BOOLEAN Server)
{
    PNEG_CONTEXT Context;

    Context = LsapSecpkgFunctions.AllocateLsaHeap(sizeof(*Context));
    if (Context == NULL)
        return NULL;

    Context->Server = Server;
    Context->Mech = Credential->Mech;
    Context->MechCredential = Credential->MechCredential;
    Context->KrbMech = Credential->KrbMech;
    Context->KrbCredential = Credential->KrbCredential;
    Context->NtlmMech = Credential->Mech;
    Context->NtlmCredential = Credential->MechCredential;
    return Context;
}


static
VOID
NegpDeleteContext(
    _In_ PNEG_CONTEXT Context)
{
    if (Context->MechContext != 0 && !Context->Detach)
        Context->Mech->Table->DeleteContext(Context->MechContext);

    if (Context->MechList != NULL)
        LsapSecpkgFunctions.FreeLsaHeap(Context->MechList);

    LsapSecpkgFunctions.FreeLsaHeap(Context);
}


/* Server side of a first message whose optimistic token is Kerberos */
static
NTSTATUS
NegpAcceptKerberos(
    _Inout_ PNEG_CONTEXT Context,
    _In_ PNEG_TOKEN Token,
    _In_opt_ PSecBuffer Bindings,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Inout_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttributes,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    SecBuffer TokenOut = {0, 0, NULL};
    SecBuffer MicOut = {0, 0, NULL};
    UCHAR NegState;
    PUCHAR Reply;
    ULONG ReplyLength;
    NTSTATUS ReturnStatus;
    NTSTATUS Status;

    Context->Mech = Context->KrbMech;
    Context->MechCredential = Context->KrbCredential;
    Context->FirstReplySent = TRUE;

    Status = NegpCallMech(Context,
                          NULL,
                          ContextRequirements,
                          TargetDataRep,
                          &Token->MechToken,
                          &Token->MechListMic,
                          Bindings,
                          &TokenOut,
                          &MicOut,
                          MappedContext,
                          ContextData);
    *ContextAttributes = Context->LastAttributes;
    if (!NT_SUCCESS(Status))
    {
        /* The KRB-ERROR still goes back so the client can react */
        if (TokenOut.cbBuffer != 0)
        {
            Reply = NegpBuildRespOid(NEG_STATE_REJECT, NULL, 0, TokenOut.pvBuffer, TokenOut.cbBuffer,
                                     NULL, 0, &ReplyLength);
            if (Reply != NULL)
                NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
        }
        NegpFreeMechOutput(&TokenOut);
        NegpFreeMechOutput(&MicOut);
        return Status;
    }

    if (MicOut.cbBuffer != 0)
        Context->Flags |= NEG_FLAG_MIC_SENT;
    if (Token->MechListMic.Length != 0)
        Context->Flags |= NEG_FLAG_MIC_VERIFIED;

    NegState = (Status == SEC_E_OK) ? NEG_STATE_ACCEPT_COMPLETED : NEG_STATE_ACCEPT_INCOMPLETE;
    Reply = NegpBuildRespOid(NegState,
                             Context->MechOid,
                             Context->MechOidLength,
                             TokenOut.pvBuffer,
                             TokenOut.cbBuffer,
                             MicOut.pvBuffer,
                             MicOut.cbBuffer,
                             &ReplyLength);
    NegpFreeMechOutput(&TokenOut);
    NegpFreeMechOutput(&MicOut);
    if (Reply == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    ReturnStatus = NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
    if (!NT_SUCCESS(ReturnStatus))
        return ReturnStatus;

    if (Status == SEC_E_OK)
        Context->Detach = TRUE;

    return Status;
}


/* Server side of the first message */
static
NTSTATUS
NegpAcceptFirst(
    _Inout_ PNEG_CONTEXT Context,
    _In_ PSecBufferDesc Input,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Inout_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttributes,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PSecBuffer InToken = NegpFindBuffer(Input, SECBUFFER_TOKEN);
    PSecBuffer Bindings = NegpFindBuffer(Input, SECBUFFER_CHANNEL_BINDINGS);
    SecBuffer TokenOut = {0, 0, NULL};
    SecBuffer MicOut = {0, 0, NULL};
    NEG_TOKEN Token;
    BOOLEAN First;
    UCHAR NegState;
    PUCHAR Reply;
    ULONG ReplyLength;
    NTSTATUS ReturnStatus;
    NTSTATUS Status;

    /* No input: the server speaks first and offers its mechanisms */
    if (InToken == NULL || InToken->cbBuffer == 0)
    {
        Reply = NegpBuildInit(NULL, 0, TRUE, &ReplyLength);
        if (Reply == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
        return NT_SUCCESS(Status) ? SEC_I_CONTINUE_NEEDED : Status;
    }

    /* A bare NTLMSSP message goes straight to NTLM */
    if (InToken->cbBuffer >= sizeof(NegpNtlmSignature) &&
        RtlCompareMemory(InToken->pvBuffer, NegpNtlmSignature, sizeof(NegpNtlmSignature)) == sizeof(NegpNtlmSignature))
    {
        LSA_SEC_HANDLE NewHandle = 0;

        Status = Context->Mech->Table->AcceptLsaModeContext(Context->MechCredential,
                                                            0,
                                                            Input,
                                                            ContextRequirements,
                                                            TargetDataRep,
                                                            &NewHandle,
                                                            Output,
                                                            ContextAttributes,
                                                            &Context->Expiry,
                                                            MappedContext,
                                                            ContextData);
        Context->MechContext = NewHandle;
        if (NT_SUCCESS(Status))
            Context->Detach = TRUE;
        return Status;
    }

    if (!NegpParseToken(InToken->pvBuffer, InToken->cbBuffer, &Token) || !Token.IsInit)
        return SEC_E_INVALID_TOKEN;

    if (!NegpSaveMechList(Context, Token.MechTypes.Data, Token.MechTypes.Length))
        return STATUS_INSUFFICIENT_RESOURCES;

    /* A leading Kerberos token goes to Kerberos when we have its keys */
    if (Context->KrbMech != NULL && Token.MechToken.Length != 0 &&
        NegpFindKerberos(Token.MechTypes, &Context->MechOid, &Context->MechOidLength, &First) && First)
    {
        return NegpAcceptKerberos(Context,
                                  &Token,
                                  Bindings,
                                  ContextRequirements,
                                  TargetDataRep,
                                  Output,
                                  ContextAttributes,
                                  MappedContext,
                                  ContextData);
    }
    Context->MechOid = NULL;
    Context->MechOidLength = 0;

    if (!NegpFindNtlm(Token.MechTypes, &First))
    {
        Reply = NegpBuildResp(NEG_STATE_REJECT, FALSE, NULL, 0, NULL, 0, &ReplyLength);
        NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
        return SEC_E_LOGON_DENIED;
    }

    Context->FirstReplySent = TRUE;

    /* The optimistic token only counts when NTLM was the client's first choice */
    if (!First || Token.MechToken.Length == 0)
    {
        if (!First)
            Context->Flags |= NEG_FLAG_MIC_REQUIRED;

        NegState = First ? NEG_STATE_ACCEPT_INCOMPLETE : NEG_STATE_REQUEST_MIC;
        Reply = NegpBuildResp(NegState, TRUE, NULL, 0, NULL, 0, &ReplyLength);
        if (Reply == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        *ContextAttributes = 0;
        Status = NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
        return NT_SUCCESS(Status) ? SEC_I_CONTINUE_NEEDED : Status;
    }

    Status = NegpCallMech(Context,
                          NULL,
                          ContextRequirements,
                          TargetDataRep,
                          &Token.MechToken,
                          &Token.MechListMic,
                          Bindings,
                          &TokenOut,
                          &MicOut,
                          MappedContext,
                          ContextData);
    *ContextAttributes = Context->LastAttributes;
    if (!NT_SUCCESS(Status))
    {
        NegpFreeMechOutput(&TokenOut);
        NegpFreeMechOutput(&MicOut);
        return Status;
    }

    if (MicOut.cbBuffer != 0)
        Context->Flags |= NEG_FLAG_MIC_SENT;
    if (Token.MechListMic.Length != 0)
        Context->Flags |= NEG_FLAG_MIC_VERIFIED;

    NegState = (Status == SEC_E_OK) ? NEG_STATE_ACCEPT_COMPLETED : NEG_STATE_ACCEPT_INCOMPLETE;
    Reply = NegpBuildResp(NegState,
                          TRUE,
                          TokenOut.pvBuffer,
                          TokenOut.cbBuffer,
                          MicOut.pvBuffer,
                          MicOut.cbBuffer,
                          &ReplyLength);
    NegpFreeMechOutput(&TokenOut);
    NegpFreeMechOutput(&MicOut);
    if (Reply == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    ReturnStatus = NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
    if (!NT_SUCCESS(ReturnStatus))
        return ReturnStatus;

    if (Status == SEC_E_OK)
        Context->Detach = TRUE;

    return Status;
}


/* Server side of every later message */
static
NTSTATUS
NegpAcceptNext(
    _Inout_ PNEG_CONTEXT Context,
    _In_ PSecBufferDesc Input,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Inout_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttributes,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PSecBuffer InToken = NegpFindBuffer(Input, SECBUFFER_TOKEN);
    PSecBuffer Bindings = NegpFindBuffer(Input, SECBUFFER_CHANNEL_BINDINGS);
    SecBuffer TokenOut = {0, 0, NULL};
    SecBuffer MicOut = {0, 0, NULL};
    NEG_TOKEN Token;
    UCHAR NegState;
    PUCHAR Reply;
    ULONG ReplyLength;
    NTSTATUS ReturnStatus;
    NTSTATUS Status;

    if (InToken == NULL || InToken->cbBuffer == 0)
        return SEC_E_INVALID_TOKEN;

    if (!NegpParseToken(InToken->pvBuffer, InToken->cbBuffer, &Token))
        return SEC_E_INVALID_TOKEN;

    /* A server that spoke first sees the client's NegTokenInit here */
    if (Token.IsInit)
    {
        BOOLEAN First;

        if (Context->MechList != NULL || !NegpFindNtlm(Token.MechTypes, &First))
            return SEC_E_INVALID_TOKEN;
        if (!NegpSaveMechList(Context, Token.MechTypes.Data, Token.MechTypes.Length))
            return STATUS_INSUFFICIENT_RESOURCES;
        if (!First)
            Context->Flags |= NEG_FLAG_MIC_REQUIRED;
    }

    if (Token.NegState == NEG_STATE_REJECT)
        return SEC_E_LOGON_DENIED;

    Status = NegpCallMech(Context,
                          NULL,
                          ContextRequirements,
                          TargetDataRep,
                          &Token.MechToken,
                          &Token.MechListMic,
                          Bindings,
                          &TokenOut,
                          &MicOut,
                          MappedContext,
                          ContextData);
    *ContextAttributes = Context->LastAttributes;
    if (!NT_SUCCESS(Status))
    {
        NegpFreeMechOutput(&TokenOut);
        NegpFreeMechOutput(&MicOut);
        return Status;
    }

    if (MicOut.cbBuffer != 0)
        Context->Flags |= NEG_FLAG_MIC_SENT;
    if (Token.MechListMic.Length != 0)
        Context->Flags |= NEG_FLAG_MIC_VERIFIED;

    NegState = (Status == SEC_E_OK) ? NEG_STATE_ACCEPT_COMPLETED : NEG_STATE_ACCEPT_INCOMPLETE;
    Reply = NegpBuildResp(NegState,
                          !Context->FirstReplySent,
                          TokenOut.pvBuffer,
                          TokenOut.cbBuffer,
                          MicOut.pvBuffer,
                          MicOut.cbBuffer,
                          &ReplyLength);
    Context->FirstReplySent = TRUE;
    NegpFreeMechOutput(&TokenOut);
    NegpFreeMechOutput(&MicOut);
    if (Reply == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    ReturnStatus = NegpReturnToken(Output, ContextRequirements, Reply, ReplyLength);
    if (!NT_SUCCESS(ReturnStatus))
        return ReturnStatus;

    if (Status == SEC_E_OK)
        Context->Detach = TRUE;

    return Status;
}


static
NTSTATUS
NTAPI
NegAcceptLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffer,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffer,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PNEG_CONTEXT Context = (PNEG_CONTEXT)ContextHandle;
    NTSTATUS Status;

    *NewContextHandle = 0;
    *ContextAttributes = 0;
    *MappedContext = FALSE;
    ContextData->pvBuffer = NULL;
    ContextData->cbBuffer = 0;

    if (Context == NULL)
    {
        if (CredentialHandle == 0)
            return SEC_E_INVALID_HANDLE;

        Context = NegpCreateContext((PNEG_CREDENTIAL)CredentialHandle, TRUE);
        if (Context == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = NegpAcceptFirst(Context,
                                 InputBuffer,
                                 ContextRequirements,
                                 TargetDataRep,
                                 OutputBuffer,
                                 ContextAttributes,
                                 MappedContext,
                                 ContextData);
        if (!NT_SUCCESS(Status))
        {
            NegpDeleteContext(Context);
            return Status;
        }
    }
    else
    {
        if (!Context->Server)
            return SEC_E_INVALID_HANDLE;

        Status = NegpAcceptNext(Context,
                                InputBuffer,
                                ContextRequirements,
                                TargetDataRep,
                                OutputBuffer,
                                ContextAttributes,
                                MappedContext,
                                ContextData);
    }

    *ExpirationTime = Context->Expiry;
    *NewContextHandle = (LSA_SEC_HANDLE)Context;
    return Status;
}


/* Drops a Kerberos attempt so the context can carry on with NTLM */
static
VOID
NegpDropKerberos(
    _Inout_ PNEG_CONTEXT Context)
{
    if (Context->MechContext != 0)
        Context->Mech->Table->DeleteContext(Context->MechContext);

    Context->MechContext = 0;
    Context->Mech = Context->NtlmMech;
    Context->MechCredential = Context->NtlmCredential;
    Context->MechOid = NULL;
    Context->MechOidLength = 0;
    Context->LastAttributes = 0;
}


/* Client first leg with Kerberos up front; any failure falls back to NTLM */
static
NTSTATUS
NegpInitKerberos(
    _Inout_ PNEG_CONTEXT Context,
    _In_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData,
    _Out_ PUCHAR *Reply,
    _Out_ PULONG ReplyLength)
{
    SecBuffer TokenOut = {0, 0, NULL};
    SecBuffer MicOut = {0, 0, NULL};
    NTSTATUS Status;

    *Reply = NULL;
    *ReplyLength = 0;

    if (!NegpSaveMechList(Context, NegpKrbMechList, sizeof(NegpKrbMechList)))
        return STATUS_INSUFFICIENT_RESOURCES;

    Context->Mech = Context->KrbMech;
    Context->MechCredential = Context->KrbCredential;
    Context->MechOid = NegpMsKrbOid;
    Context->MechOidLength = sizeof(NegpMsKrbOid);

    Status = NegpCallMech(Context,
                          TargetName,
                          ContextRequirements,
                          TargetDataRep,
                          NULL,
                          NULL,
                          NULL,
                          &TokenOut,
                          &MicOut,
                          MappedContext,
                          ContextData);
    if (NT_SUCCESS(Status))
    {
        *Reply = NegpBuildInitList(NegpKrbMechList, sizeof(NegpKrbMechList),
                                   TokenOut.pvBuffer, TokenOut.cbBuffer, FALSE, ReplyLength);
        if (*Reply == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    NegpFreeMechOutput(&TokenOut);
    NegpFreeMechOutput(&MicOut);

    if (!NT_SUCCESS(Status))
    {
        if (ContextData->pvBuffer != NULL)
            LsapSecpkgFunctions.FreeLsaHeap(ContextData->pvBuffer);
        ContextData->pvBuffer = NULL;
        ContextData->cbBuffer = 0;
        *MappedContext = FALSE;

        LsapSecpkgFunctions.FreeLsaHeap(Context->MechList);
        Context->MechList = NULL;
        Context->MechListLength = 0;
        NegpDropKerberos(Context);
    }

    return Status;
}


static
BOOLEAN
NegpIsKerberosOid(
    _In_ PNEG_DER Oid)
{
    return (Oid->Length == sizeof(NegpMsKrbOid) &&
            RtlCompareMemory(Oid->Data, NegpMsKrbOid, sizeof(NegpMsKrbOid)) == sizeof(NegpMsKrbOid)) ||
           (Oid->Length == sizeof(NegpKrbOid) &&
            RtlCompareMemory(Oid->Data, NegpKrbOid, sizeof(NegpKrbOid)) == sizeof(NegpKrbOid));
}


static
NTSTATUS
NTAPI
NegInitLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc InputBuffers,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffers,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    static const UCHAR NtlmMechList[] = {0x30, 0x0C, 0x06, 0x0A, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0A};
    PNEG_CONTEXT Context = (PNEG_CONTEXT)ContextHandle;
    SecBuffer TokenOut = {0, 0, NULL};
    SecBuffer MicOut = {0, 0, NULL};
    PSecBuffer InToken;
    NEG_TOKEN Token;
    BOOLEAN Created = FALSE;
    PUCHAR Reply = NULL;
    ULONG ReplyLength = 0;
    NTSTATUS ReturnStatus;
    NTSTATUS Status;

    *NewContextHandle = 0;
    *ContextAttributes = 0;
    *MappedContext = FALSE;
    ContextData->pvBuffer = NULL;
    ContextData->cbBuffer = 0;

    if (Context == NULL)
    {
        if (CredentialHandle == 0)
            return SEC_E_INVALID_HANDLE;

        Context = NegpCreateContext((PNEG_CREDENTIAL)CredentialHandle, FALSE);
        if (Context == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        Created = TRUE;

        Status = STATUS_UNSUCCESSFUL;
        if (Context->KrbMech != NULL && TargetName != NULL && TargetName->Length != 0)
        {
            Status = NegpInitKerberos(Context,
                                      TargetName,
                                      ContextRequirements,
                                      TargetDataRep,
                                      MappedContext,
                                      ContextData,
                                      &Reply,
                                      &ReplyLength);
        }

        if (!NT_SUCCESS(Status))
        {
            if (!NegpSaveMechList(Context, NtlmMechList, sizeof(NtlmMechList)))
            {
                NegpDeleteContext(Context);
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Status = NegpCallMech(Context,
                                  TargetName,
                                  ContextRequirements,
                                  TargetDataRep,
                                  NULL,
                                  NULL,
                                  NULL,
                                  &TokenOut,
                                  &MicOut,
                                  MappedContext,
                                  ContextData);
            if (NT_SUCCESS(Status))
                Reply = NegpBuildInit(TokenOut.pvBuffer, TokenOut.cbBuffer, FALSE, &ReplyLength);
        }
    }
    else
    {
        if (Context->Server)
            return SEC_E_INVALID_HANDLE;

        InToken = NegpFindBuffer(InputBuffers, SECBUFFER_TOKEN);
        if (InToken == NULL || !NegpParseToken(InToken->pvBuffer, InToken->cbBuffer, &Token) || Token.IsInit)
            return SEC_E_INVALID_TOKEN;

        if (Token.NegState == NEG_STATE_REJECT)
            return SEC_E_LOGON_DENIED;

        if (Token.NegState == NEG_STATE_REQUEST_MIC)
            Context->Flags |= NEG_FLAG_MIC_REQUIRED;

        /* A server without Kerberos picks NTLM from our list; start it now */
        if (Context->MechOid != NULL && Token.SupportedMech.Length == sizeof(NegpNtlmOid) &&
            RtlCompareMemory(Token.SupportedMech.Data, NegpNtlmOid, sizeof(NegpNtlmOid)) == sizeof(NegpNtlmOid))
        {
            NegpDropKerberos(Context);
            Context->Flags |= NEG_FLAG_MIC_REQUIRED;
            Token.MechToken.Length = 0;
            Token.MechListMic.Length = 0;
        }
        else if (Context->MechOid != NULL)
        {
            if (Token.SupportedMech.Length != 0 && !NegpIsKerberosOid(&Token.SupportedMech))
                return SEC_E_INVALID_TOKEN;
        }
        else if (Token.SupportedMech.Length != 0 &&
                 (Token.SupportedMech.Length != sizeof(NegpNtlmOid) ||
                  RtlCompareMemory(Token.SupportedMech.Data, NegpNtlmOid, sizeof(NegpNtlmOid)) != sizeof(NegpNtlmOid)))
        {
            return SEC_E_INVALID_TOKEN;
        }

        Status = NegpCallMech(Context,
                              TargetName,
                              ContextRequirements,
                              TargetDataRep,
                              &Token.MechToken,
                              &Token.MechListMic,
                              NULL,
                              &TokenOut,
                              &MicOut,
                              MappedContext,
                              ContextData);
        if (NT_SUCCESS(Status))
        {
            if (MicOut.cbBuffer != 0)
                Context->Flags |= NEG_FLAG_MIC_SENT;
            if (Token.MechListMic.Length != 0)
                Context->Flags |= NEG_FLAG_MIC_VERIFIED;

            if (TokenOut.cbBuffer != 0 || MicOut.cbBuffer != 0)
            {
                Reply = NegpBuildResp(NEG_STATE_ABSENT,
                                      FALSE,
                                      TokenOut.pvBuffer,
                                      TokenOut.cbBuffer,
                                      MicOut.pvBuffer,
                                      MicOut.cbBuffer,
                                      &ReplyLength);
            }
        }
    }

    *ContextAttributes = Context->LastAttributes;
    NegpFreeMechOutput(&TokenOut);
    NegpFreeMechOutput(&MicOut);

    if (NT_SUCCESS(Status) && Created && Reply == NULL)
        Status = STATUS_INSUFFICIENT_RESOURCES;

    if (NT_SUCCESS(Status))
    {
        ReturnStatus = NegpReturnToken(OutputBuffers, ContextRequirements, Reply, ReplyLength);
        if (!NT_SUCCESS(ReturnStatus))
            Status = ReturnStatus;
    }
    else if (Reply != NULL)
    {
        LsapSecpkgFunctions.FreeLsaHeap(Reply);
    }

    if (!NT_SUCCESS(Status))
    {
        if (Created)
            NegpDeleteContext(Context);
        return Status;
    }

    if (Status == SEC_E_OK)
        Context->Detach = TRUE;

    *ExpirationTime = Context->Expiry;
    *NewContextHandle = (LSA_SEC_HANDLE)Context;
    return Status;
}


static
NTSTATUS
NTAPI
NegDeleteContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PNEG_CONTEXT Context = (PNEG_CONTEXT)ContextHandle;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    NegpDeleteContext(Context);
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
NegQueryContextAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    PNEG_CONTEXT Context = (PNEG_CONTEXT)ContextHandle;
    PSecPkgContext_Sizes Sizes;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    if (ContextAttribute == SECPKG_ATTR_SIZES)
    {
        Sizes = Buffer;
        RtlZeroMemory(Sizes, sizeof(*Sizes));
        Sizes->cbMaxToken = NEG_MAX_TOKEN;
        return STATUS_SUCCESS;
    }

    if (Context->MechContext != 0 && Context->Mech->Table->SpQueryContextAttributes != NULL)
        return Context->Mech->Table->SpQueryContextAttributes(Context->MechContext, ContextAttribute, Buffer);

    return SEC_E_UNSUPPORTED_FUNCTION;
}


/**
 * @brief Gives a finished mechanism context to the package manager.
 *
 * Once the mechanism is done the caller's handle belongs to it, the way
 * Negotiate swaps handles on Windows. The Negotiate context is freed.
 */
BOOLEAN
NegDetachMechContext(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Out_ PULONG MechPackageId,
    _Out_ PLSA_SEC_HANDLE MechContextHandle)
{
    PNEG_CONTEXT Context = (PNEG_CONTEXT)ContextHandle;

    if (Context == NULL || !Context->Detach || Context->MechContext == 0)
        return FALSE;

    *MechPackageId = Context->Mech->Id;
    *MechContextHandle = Context->MechContext;

    NegpDeleteContext(Context);
    return TRUE;
}


SECPKG_FUNCTION_TABLE NegFunctionTable =
{
    .Initialize = NegInitialize,
    .Shutdown = NegShutdown,
    .GetInfo = NegGetInfo,
    .SpAcquireCredentialsHandle = NegAcquireCredentialsHandle,
    .SpQueryCredentialsAttributes = NegQueryCredentialsAttributes,
    .FreeCredentialsHandle = NegFreeCredentialsHandle,
    .InitLsaModeContext = NegInitLsaModeContext,
    .AcceptLsaModeContext = NegAcceptLsaModeContext,
    .DeleteContext = NegDeleteContext,
    .SpQueryContextAttributes = NegQueryContextAttributes,
};

/* EOF */
