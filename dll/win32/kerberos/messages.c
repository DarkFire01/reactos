/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Encoding and decoding of RFC 4120 messages
 */

#include "kerbp.h"

/* 1.2.840.113554.1.2.2 and the Microsoft variant 1.2.840.48018.1.2.2 */
static const UCHAR KrbOid[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x12, 0x01, 0x02, 0x02};
static const UCHAR KrbMsOid[] = {0x2A, 0x86, 0x48, 0x82, 0xF7, 0x12, 0x01, 0x02, 0x02};

#define KRB_BAD_MESSAGE     SEC_E_INVALID_TOKEN

/* SHARED PIECES ************************************************************/

static
VOID
KrbWriteName(
    _Inout_ PKRB_DERW Writer,
    _In_ const KRB_NAME *Name)
{
    ULONG Index;

    KrbDerwOpen(Writer, DER_SEQUENCE);
    KrbDerwFieldInt(Writer, 0, Name->Type);
    KrbDerwOpen(Writer, DER_CONTEXT(1));
    KrbDerwOpen(Writer, DER_SEQUENCE);
    for (Index = 0; Index < Name->Count; Index++)
        KrbDerwString(Writer, &Name->Part[Index]);
    KrbDerwClose(Writer);
    KrbDerwClose(Writer);
    KrbDerwClose(Writer);
}


static
BOOLEAN
KrbReadName(
    _Inout_ PKRB_DER Field,
    _Out_ PKRB_NAME Name)
{
    KRB_DER Seq;
    KRB_DER Parts;
    KRB_DER List;
    LONGLONG Type;

    RtlZeroMemory(Name, sizeof(*Name));

    if (!KrbDerRead(Field, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Type) ||
        !KrbDerField(&Seq, 1, &Parts) ||
        !KrbDerRead(&Parts, DER_SEQUENCE, &List, NULL))
    {
        return FALSE;
    }

    Name->Type = (LONG)Type;
    while (List.Left != 0)
    {
        if (Name->Count >= KRB_MAX_NAME_PARTS ||
            !KrbDerString(&List, &Name->Part[Name->Count]))
        {
            return FALSE;
        }
        Name->Count++;
    }

    return TRUE;
}


static
VOID
KrbWriteEncData(
    _Inout_ PKRB_DERW Writer,
    _In_ const KRB_ENC_DATA *EncData)
{
    KrbDerwOpen(Writer, DER_SEQUENCE);
    KrbDerwFieldInt(Writer, 0, EncData->EType);
    if (EncData->HasKvno)
        KrbDerwFieldInt(Writer, 1, EncData->Kvno);
    KrbDerwFieldOctets(Writer, 2, EncData->Cipher.Data, EncData->Cipher.Length);
    KrbDerwClose(Writer);
}


static
BOOLEAN
KrbReadEncData(
    _Inout_ PKRB_DER Field,
    _Out_ PKRB_ENC_DATA EncData)
{
    KRB_DER Seq;
    LONGLONG Value;

    RtlZeroMemory(EncData, sizeof(*EncData));

    if (!KrbDerRead(Field, DER_SEQUENCE, &Seq, NULL) || !KrbDerFieldInt(&Seq, 0, &Value))
        return FALSE;

    EncData->EType = (LONG)Value;
    if (KrbDerPeek(&Seq, DER_CONTEXT(1)))
    {
        if (!KrbDerFieldInt(&Seq, 1, &Value))
            return FALSE;
        EncData->Kvno = (ULONG)Value;
        EncData->HasKvno = TRUE;
    }

    return KrbDerFieldOctets(&Seq, 2, &EncData->Cipher);
}


static
VOID
KrbWriteKey(
    _Inout_ PKRB_DERW Writer,
    _In_ const KRB_KEY *Key)
{
    KrbDerwOpen(Writer, DER_SEQUENCE);
    KrbDerwFieldInt(Writer, 0, Key->EType);
    KrbDerwFieldOctets(Writer, 1, Key->Value, Key->Length);
    KrbDerwClose(Writer);
}


static
BOOLEAN
KrbReadKey(
    _Inout_ PKRB_DER Field,
    _Out_ PKRB_KEY Key)
{
    KRB_DER Seq;
    KRB_DATA Value;
    LONGLONG Type;

    RtlZeroMemory(Key, sizeof(*Key));

    if (!KrbDerRead(Field, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Type) ||
        !KrbDerFieldOctets(&Seq, 1, &Value) ||
        Value.Length > sizeof(Key->Value))
    {
        return FALSE;
    }

    Key->EType = (LONG)Type;
    Key->Length = Value.Length;
    RtlCopyMemory(Key->Value, Value.Data, Value.Length);
    return TRUE;
}


static
BOOLEAN
KrbReadTicketTlv(
    _Inout_ PKRB_DER Reader,
    _Out_ PKRB_TICKET Ticket)
{
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Vno;

    RtlZeroMemory(Ticket, sizeof(*Ticket));

    if (!KrbDerRead(Reader, DER_APPLICATION(1), &App, &Ticket->Raw) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Vno) ||
        Vno != KRB_PVNO ||
        !KrbDerFieldString(&Seq, 1, &Ticket->Realm) ||
        !KrbDerField(&Seq, 2, &Field) ||
        !KrbReadName(&Field, &Ticket->Name) ||
        !KrbDerField(&Seq, 3, &Field) ||
        !KrbReadEncData(&Field, &Ticket->EncPart))
    {
        return FALSE;
    }

    return TRUE;
}


static
BOOLEAN
KrbReadPaSequence(
    _Inout_ PKRB_DER Field,
    _Out_ PKRB_PA_LIST List)
{
    KRB_DER Seq;

    RtlZeroMemory(List, sizeof(*List));

    if (!KrbDerRead(Field, DER_SEQUENCE, &Seq, NULL))
        return FALSE;

    while (Seq.Left != 0)
    {
        KRB_DER Entry;
        LONGLONG Type;

        if (!KrbDerRead(&Seq, DER_SEQUENCE, &Entry, NULL))
            return FALSE;

        /* Extra entries past the table are dropped, not fatal */
        if (List->Count >= KRB_MAX_PA)
            continue;

        if (!KrbDerFieldInt(&Entry, 1, &Type) ||
            !KrbDerFieldOctets(&Entry, 2, &List->Entry[List->Count].Value))
        {
            return FALSE;
        }

        List->Entry[List->Count].Type = (LONG)Type;
        List->Count++;
    }

    return TRUE;
}


static
VOID
KrbWritePaSequence(
    _Inout_ PKRB_DERW Writer,
    _In_reads_(Count) const KRB_PA_DATA *PaData,
    _In_ ULONG Count)
{
    ULONG Index;

    KrbDerwOpen(Writer, DER_SEQUENCE);
    for (Index = 0; Index < Count; Index++)
    {
        KrbDerwOpen(Writer, DER_SEQUENCE);
        KrbDerwFieldInt(Writer, 1, PaData[Index].Type);
        KrbDerwFieldOctets(Writer, 2, PaData[Index].Value.Data, PaData[Index].Value.Length);
        KrbDerwClose(Writer);
    }
    KrbDerwClose(Writer);
}


const KRB_PA_DATA *
KrbFindPa(
    _In_ const KRB_PA_LIST *List,
    _In_ LONG Type)
{
    ULONG Index;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (List->Entry[Index].Type == Type)
            return &List->Entry[Index];
    }

    return NULL;
}


/* KDC EXCHANGES ************************************************************/

NTSTATUS
KrbEncodeReqBody(
    _In_ const KRB_REQ_BODY *Body,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;
    ULONG Index;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_SEQUENCE);

    KrbDerwOpen(&Writer, DER_CONTEXT(0));
    KrbDerwBits(&Writer, Body->Options);
    KrbDerwClose(&Writer);

    if (Body->CName != NULL)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(1));
        KrbWriteName(&Writer, Body->CName);
        KrbDerwClose(&Writer);
    }

    KrbDerwFieldString(&Writer, 2, Body->Realm);

    if (Body->SName != NULL)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(3));
        KrbWriteName(&Writer, Body->SName);
        KrbDerwClose(&Writer);
    }

    KrbDerwFieldTime(&Writer, 5, &Body->Till);
    if (Body->HasRTime)
        KrbDerwFieldTime(&Writer, 6, &Body->RTime);
    KrbDerwFieldInt(&Writer, 7, Body->Nonce);

    KrbDerwOpen(&Writer, DER_CONTEXT(8));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    for (Index = 0; Index < Body->ETypeCount; Index++)
        KrbDerwInt(&Writer, Body->ETypes[Index]);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);

    if (Body->AdditionalTicket != NULL)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(11));
        KrbDerwOpen(&Writer, DER_SEQUENCE);
        KrbDerwRaw(&Writer, Body->AdditionalTicket->Data, Body->AdditionalTicket->Length);
        KrbDerwClose(&Writer);
        KrbDerwClose(&Writer);
    }

    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbEncodeKdcReq(
    _In_ LONG MsgType,
    _In_reads_(PaCount) const KRB_PA_DATA *PaData,
    _In_ ULONG PaCount,
    _In_ const KRB_DATA *Body,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(MsgType));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 1, KRB_PVNO);
    KrbDerwFieldInt(&Writer, 2, MsgType);
    if (PaCount != 0)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(3));
        KrbWritePaSequence(&Writer, PaData, PaCount);
        KrbDerwClose(&Writer);
    }
    KrbDerwOpen(&Writer, DER_CONTEXT(4));
    KrbDerwRaw(&Writer, Body->Data, Body->Length);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeKdcRep(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_KDC_REP Rep)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;
    UCHAR Tag;

    RtlZeroMemory(Rep, sizeof(*Rep));
    KrbDerInit(&Reader, Data);

    if (Reader.Left == 0)
        return KRB_BAD_MESSAGE;

    Tag = Reader.Ptr[0];
    if (Tag != DER_APPLICATION(KRB_MSG_AS_REP) && Tag != DER_APPLICATION(KRB_MSG_TGS_REP))
        return KRB_BAD_MESSAGE;

    if (!KrbDerRead(&Reader, Tag, &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Value) ||
        Value != KRB_PVNO ||
        !KrbDerFieldInt(&Seq, 1, &Value))
    {
        return KRB_BAD_MESSAGE;
    }

    Rep->MsgType = (LONG)Value;

    if (KrbDerField(&Seq, 2, &Field) && !KrbReadPaSequence(&Field, &Rep->PaData))
        return KRB_BAD_MESSAGE;

    if (!KrbDerFieldString(&Seq, 3, &Rep->CRealm) ||
        !KrbDerField(&Seq, 4, &Field) ||
        !KrbReadName(&Field, &Rep->CName) ||
        !KrbDerField(&Seq, 5, &Field) ||
        !KrbReadTicketTlv(&Field, &Rep->Ticket) ||
        !KrbDerField(&Seq, 6, &Field) ||
        !KrbReadEncData(&Field, &Rep->EncPart))
    {
        return KRB_BAD_MESSAGE;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbDecodeEncKdcRep(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_KDC_REP Part)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;

    RtlZeroMemory(Part, sizeof(*Part));
    KrbDerInit(&Reader, Data);

    /* Some KDCs answer an AS request with the TGS tag, accept both */
    if (!KrbDerRead(&Reader, DER_APPLICATION(25), &App, NULL) &&
        !KrbDerRead(&Reader, DER_APPLICATION(26), &App, NULL))
    {
        return KRB_BAD_MESSAGE;
    }

    if (!KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerField(&Seq, 0, &Field) ||
        !KrbReadKey(&Field, &Part->Key) ||
        !KrbDerField(&Seq, 1, &Field) ||
        !KrbDerFieldInt(&Seq, 2, &Value))
    {
        return KRB_BAD_MESSAGE;
    }

    Part->Nonce = (ULONG)Value;

    if (KrbDerPeek(&Seq, DER_CONTEXT(3)))
    {
        if (!KrbDerFieldTime(&Seq, 3, &Part->KeyExpiration))
            return KRB_BAD_MESSAGE;
        Part->HasKeyExpiration = TRUE;
    }

    if (!KrbDerFieldBits(&Seq, 4, &Part->Flags) || !KrbDerFieldTime(&Seq, 5, &Part->AuthTime))
        return KRB_BAD_MESSAGE;

    Part->StartTime = Part->AuthTime;
    if (KrbDerPeek(&Seq, DER_CONTEXT(6)) && !KrbDerFieldTime(&Seq, 6, &Part->StartTime))
        return KRB_BAD_MESSAGE;

    if (!KrbDerFieldTime(&Seq, 7, &Part->EndTime))
        return KRB_BAD_MESSAGE;

    if (KrbDerPeek(&Seq, DER_CONTEXT(8)) && !KrbDerFieldTime(&Seq, 8, &Part->RenewTill))
        return KRB_BAD_MESSAGE;

    if (!KrbDerFieldString(&Seq, 9, &Part->SRealm) ||
        !KrbDerField(&Seq, 10, &Field) ||
        !KrbReadName(&Field, &Part->SName))
    {
        return KRB_BAD_MESSAGE;
    }

    if (KrbDerField(&Seq, 11, &Field))
        RtlZeroMemory(&Field, sizeof(Field));

    if (KrbDerField(&Seq, 12, &Field) && !KrbReadPaSequence(&Field, &Part->PaData))
        return KRB_BAD_MESSAGE;

    return STATUS_SUCCESS;
}


NTSTATUS
KrbDecodeError(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ERROR Error)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;

    RtlZeroMemory(Error, sizeof(*Error));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(KRB_MSG_ERROR), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Value) ||
        !KrbDerFieldInt(&Seq, 1, &Value) ||
        Value != KRB_MSG_ERROR)
    {
        return KRB_BAD_MESSAGE;
    }

    KrbDerField(&Seq, 2, &Field);
    KrbDerField(&Seq, 3, &Field);

    if (!KrbDerFieldTime(&Seq, 4, &Error->STime) || !KrbDerFieldInt(&Seq, 5, &Value))
        return KRB_BAD_MESSAGE;
    Error->SUsec = (ULONG)Value;

    if (!KrbDerFieldInt(&Seq, 6, &Value))
        return KRB_BAD_MESSAGE;
    Error->Code = (LONG)Value;

    if (KrbDerPeek(&Seq, DER_CONTEXT(7)) && !KrbDerFieldString(&Seq, 7, &Error->CRealm))
        return KRB_BAD_MESSAGE;
    if (KrbDerField(&Seq, 8, &Field) && !KrbReadName(&Field, &Error->CName))
        return KRB_BAD_MESSAGE;

    if (!KrbDerFieldString(&Seq, 9, &Error->Realm) ||
        !KrbDerField(&Seq, 10, &Field) ||
        !KrbReadName(&Field, &Error->SName))
    {
        return KRB_BAD_MESSAGE;
    }

    if (KrbDerPeek(&Seq, DER_CONTEXT(11)))
        KrbDerFieldString(&Seq, 11, &Error->EText);
    if (KrbDerPeek(&Seq, DER_CONTEXT(12)))
        KrbDerFieldOctets(&Seq, 12, &Error->EData);

    return STATUS_SUCCESS;
}


NTSTATUS
KrbEncodeError(
    _In_ LONG Code,
    _In_ const KRB_DATA *Realm,
    _In_ const KRB_NAME *SName,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;
    LARGE_INTEGER Now;
    ULONG Usec;

    KrbGetTime(&Now, &Usec);

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(KRB_MSG_ERROR));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 0, KRB_PVNO);
    KrbDerwFieldInt(&Writer, 1, KRB_MSG_ERROR);
    KrbDerwFieldTime(&Writer, 4, &Now);
    KrbDerwFieldInt(&Writer, 5, Usec);
    KrbDerwFieldInt(&Writer, 6, Code);
    KrbDerwFieldString(&Writer, 9, Realm);
    KrbDerwOpen(&Writer, DER_CONTEXT(10));
    KrbWriteName(&Writer, SName);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodePaList(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_PA_LIST List)
{
    KRB_DER Reader;

    KrbDerInit(&Reader, Data);
    return KrbReadPaSequence(&Reader, List) ? STATUS_SUCCESS : KRB_BAD_MESSAGE;
}


NTSTATUS
KrbDecodeETypeInfo2(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ETYPE_INFO Info)
{
    KRB_DER Reader;
    KRB_DER Seq;

    RtlZeroMemory(Info, sizeof(*Info));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_SEQUENCE, &Seq, NULL))
        return KRB_BAD_MESSAGE;

    while (Seq.Left != 0 && Info->Count < KRB_MAX_ETYPES)
    {
        KRB_DER Entry;
        LONGLONG EType;

        if (!KrbDerRead(&Seq, DER_SEQUENCE, &Entry, NULL) || !KrbDerFieldInt(&Entry, 0, &EType))
            return KRB_BAD_MESSAGE;

        Info->Entry[Info->Count].EType = (LONG)EType;
        if (KrbDerPeek(&Entry, DER_CONTEXT(1)))
        {
            if (!KrbDerFieldString(&Entry, 1, &Info->Entry[Info->Count].Salt))
                return KRB_BAD_MESSAGE;
            Info->Entry[Info->Count].HasSalt = TRUE;
        }
        if (KrbDerPeek(&Entry, DER_CONTEXT(2)) &&
            !KrbDerFieldOctets(&Entry, 2, &Info->Entry[Info->Count].Params))
        {
            return KRB_BAD_MESSAGE;
        }

        Info->Count++;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbEncodeEncData(
    _In_ const KRB_ENC_DATA *EncData,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbWriteEncData(&Writer, EncData);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeEncData(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_DATA EncData)
{
    KRB_DER Reader;

    KrbDerInit(&Reader, Data);
    return KrbReadEncData(&Reader, EncData) ? STATUS_SUCCESS : KRB_BAD_MESSAGE;
}


NTSTATUS
KrbEncodePaEncTs(
    _In_ const LARGE_INTEGER *Time,
    _In_ ULONG Usec,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldTime(&Writer, 0, Time);
    KrbDerwFieldInt(&Writer, 1, Usec);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbEncodePacRequest(
    _In_ BOOLEAN IncludePac,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;
    UCHAR Value = IncludePac ? 0xFF : 0x00;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwOpen(&Writer, DER_CONTEXT(0));
    KrbDerwTlv(&Writer, DER_BOOLEAN, &Value, 1);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbEncodePacOptions(
    _In_ ULONG Flags,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwOpen(&Writer, DER_CONTEXT(0));
    KrbDerwBits(&Writer, Flags);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


/* AP EXCHANGE **************************************************************/

NTSTATUS
KrbEncodeAuthenticator(
    _In_ const KRB_AUTHENTICATOR *Auth,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(2));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 0, KRB_PVNO);
    KrbDerwFieldString(&Writer, 1, &Auth->CRealm);
    KrbDerwOpen(&Writer, DER_CONTEXT(2));
    KrbWriteName(&Writer, &Auth->CName);
    KrbDerwClose(&Writer);

    if (Auth->HasChecksum)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(3));
        KrbDerwOpen(&Writer, DER_SEQUENCE);
        KrbDerwFieldInt(&Writer, 0, Auth->ChecksumType);
        KrbDerwFieldOctets(&Writer, 1, Auth->Checksum.Data, Auth->Checksum.Length);
        KrbDerwClose(&Writer);
        KrbDerwClose(&Writer);
    }

    KrbDerwFieldInt(&Writer, 4, Auth->CUsec);
    KrbDerwFieldTime(&Writer, 5, &Auth->CTime);

    if (Auth->HasSubkey)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(6));
        KrbWriteKey(&Writer, &Auth->Subkey);
        KrbDerwClose(&Writer);
    }

    if (Auth->HasSeq)
        KrbDerwFieldInt(&Writer, 7, Auth->Seq);

    if (Auth->AuthData.Length != 0)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(8));
        KrbDerwRaw(&Writer, Auth->AuthData.Data, Auth->AuthData.Length);
        KrbDerwClose(&Writer);
    }

    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeAuthenticator(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_AUTHENTICATOR Auth)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;

    RtlZeroMemory(Auth, sizeof(*Auth));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(2), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Value) ||
        Value != KRB_PVNO ||
        !KrbDerFieldString(&Seq, 1, &Auth->CRealm) ||
        !KrbDerField(&Seq, 2, &Field) ||
        !KrbReadName(&Field, &Auth->CName))
    {
        return KRB_BAD_MESSAGE;
    }

    if (KrbDerField(&Seq, 3, &Field))
    {
        KRB_DER Cksum;

        if (!KrbDerRead(&Field, DER_SEQUENCE, &Cksum, NULL) ||
            !KrbDerFieldInt(&Cksum, 0, &Value) ||
            !KrbDerFieldOctets(&Cksum, 1, &Auth->Checksum))
        {
            return KRB_BAD_MESSAGE;
        }
        Auth->ChecksumType = (LONG)Value;
        Auth->HasChecksum = TRUE;
    }

    if (!KrbDerFieldInt(&Seq, 4, &Value))
        return KRB_BAD_MESSAGE;
    Auth->CUsec = (ULONG)Value;

    if (!KrbDerFieldTime(&Seq, 5, &Auth->CTime))
        return KRB_BAD_MESSAGE;

    if (KrbDerField(&Seq, 6, &Field))
    {
        if (!KrbReadKey(&Field, &Auth->Subkey))
            return KRB_BAD_MESSAGE;
        Auth->HasSubkey = TRUE;
    }

    if (KrbDerPeek(&Seq, DER_CONTEXT(7)))
    {
        if (!KrbDerFieldInt(&Seq, 7, &Value))
            return KRB_BAD_MESSAGE;
        Auth->Seq = (ULONG)Value;
        Auth->HasSeq = TRUE;
    }

    if (KrbDerField(&Seq, 8, &Field))
    {
        Auth->AuthData.Data = (PUCHAR)Field.Ptr;
        Auth->AuthData.Length = Field.Left;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbEncodeApReq(
    _In_ ULONG Options,
    _In_ const KRB_DATA *Ticket,
    _In_ const KRB_ENC_DATA *Authenticator,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(KRB_MSG_AP_REQ));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 0, KRB_PVNO);
    KrbDerwFieldInt(&Writer, 1, KRB_MSG_AP_REQ);
    KrbDerwOpen(&Writer, DER_CONTEXT(2));
    KrbDerwBits(&Writer, Options);
    KrbDerwClose(&Writer);
    KrbDerwOpen(&Writer, DER_CONTEXT(3));
    KrbDerwRaw(&Writer, Ticket->Data, Ticket->Length);
    KrbDerwClose(&Writer);
    KrbDerwOpen(&Writer, DER_CONTEXT(4));
    KrbWriteEncData(&Writer, Authenticator);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeApReq(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_AP_REQ ApReq)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;

    RtlZeroMemory(ApReq, sizeof(*ApReq));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(KRB_MSG_AP_REQ), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Value) ||
        Value != KRB_PVNO ||
        !KrbDerFieldInt(&Seq, 1, &Value) ||
        Value != KRB_MSG_AP_REQ ||
        !KrbDerFieldBits(&Seq, 2, &ApReq->Options) ||
        !KrbDerField(&Seq, 3, &Field) ||
        !KrbReadTicketTlv(&Field, &ApReq->Ticket) ||
        !KrbDerField(&Seq, 4, &Field) ||
        !KrbReadEncData(&Field, &ApReq->Authenticator))
    {
        return KRB_BAD_MESSAGE;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbDecodeTicket(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_TICKET Ticket)
{
    KRB_DER Reader;

    KrbDerInit(&Reader, Data);
    return KrbReadTicketTlv(&Reader, Ticket) ? STATUS_SUCCESS : KRB_BAD_MESSAGE;
}


NTSTATUS
KrbDecodeEncTicket(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_TICKET Part)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;

    RtlZeroMemory(Part, sizeof(*Part));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(3), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldBits(&Seq, 0, &Part->Flags) ||
        !KrbDerField(&Seq, 1, &Field) ||
        !KrbReadKey(&Field, &Part->Key) ||
        !KrbDerFieldString(&Seq, 2, &Part->CRealm) ||
        !KrbDerField(&Seq, 3, &Field) ||
        !KrbReadName(&Field, &Part->CName) ||
        !KrbDerField(&Seq, 4, &Field) ||
        !KrbDerFieldTime(&Seq, 5, &Part->AuthTime))
    {
        return KRB_BAD_MESSAGE;
    }

    Part->StartTime = Part->AuthTime;
    if (KrbDerPeek(&Seq, DER_CONTEXT(6)) && !KrbDerFieldTime(&Seq, 6, &Part->StartTime))
        return KRB_BAD_MESSAGE;
    if (!KrbDerFieldTime(&Seq, 7, &Part->EndTime))
        return KRB_BAD_MESSAGE;
    if (KrbDerPeek(&Seq, DER_CONTEXT(8)) && !KrbDerFieldTime(&Seq, 8, &Part->RenewTill))
        return KRB_BAD_MESSAGE;

    KrbDerField(&Seq, 9, &Field);
    if (KrbDerField(&Seq, 10, &Field))
    {
        Part->AuthData.Data = (PUCHAR)Field.Ptr;
        Part->AuthData.Length = Field.Left;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbEncodeApRepPart(
    _In_ const KRB_AP_REP_PART *Part,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(27));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldTime(&Writer, 0, &Part->CTime);
    KrbDerwFieldInt(&Writer, 1, Part->CUsec);
    if (Part->HasSubkey)
    {
        KrbDerwOpen(&Writer, DER_CONTEXT(2));
        KrbWriteKey(&Writer, &Part->Subkey);
        KrbDerwClose(&Writer);
    }
    if (Part->HasSeq)
        KrbDerwFieldInt(&Writer, 3, Part->Seq);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeApRepPart(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_AP_REP_PART Part)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;

    RtlZeroMemory(Part, sizeof(*Part));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(27), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldTime(&Seq, 0, &Part->CTime) ||
        !KrbDerFieldInt(&Seq, 1, &Value))
    {
        return KRB_BAD_MESSAGE;
    }

    Part->CUsec = (ULONG)Value;

    if (KrbDerField(&Seq, 2, &Field))
    {
        if (!KrbReadKey(&Field, &Part->Subkey))
            return KRB_BAD_MESSAGE;
        Part->HasSubkey = TRUE;
    }

    if (KrbDerPeek(&Seq, DER_CONTEXT(3)))
    {
        if (!KrbDerFieldInt(&Seq, 3, &Value))
            return KRB_BAD_MESSAGE;
        Part->Seq = (ULONG)Value;
        Part->HasSeq = TRUE;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbEncodeApRep(
    _In_ const KRB_ENC_DATA *EncPart,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(KRB_MSG_AP_REP));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 0, KRB_PVNO);
    KrbDerwFieldInt(&Writer, 1, KRB_MSG_AP_REP);
    KrbDerwOpen(&Writer, DER_CONTEXT(2));
    KrbWriteEncData(&Writer, EncPart);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeApRep(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_DATA EncPart)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    LONGLONG Value;

    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(KRB_MSG_AP_REP), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Value) ||
        Value != KRB_PVNO ||
        !KrbDerFieldInt(&Seq, 1, &Value) ||
        Value != KRB_MSG_AP_REP ||
        !KrbDerField(&Seq, 2, &Field) ||
        !KrbReadEncData(&Field, EncPart))
    {
        return KRB_BAD_MESSAGE;
    }

    return STATUS_SUCCESS;
}


/* S4U AND CREDENTIAL TRANSFER **********************************************/

NTSTATUS
KrbEncodePaForUser(
    _In_ const KRB_NAME *UserName,
    _In_ const KRB_DATA *UserRealm,
    _In_reads_bytes_(ChecksumLength) const UCHAR *Checksum,
    _In_ ULONG ChecksumLength,
    _Out_ PKRB_DATA Out)
{
    static const KRB_DATA Package = {sizeof("Kerberos") - 1, (PUCHAR)"Kerberos"};
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwOpen(&Writer, DER_CONTEXT(0));
    KrbWriteName(&Writer, UserName);
    KrbDerwClose(&Writer);
    KrbDerwFieldString(&Writer, 1, UserRealm);
    KrbDerwOpen(&Writer, DER_CONTEXT(2));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 0, KRB_CKSUM_HMAC_MD5);
    KrbDerwFieldOctets(&Writer, 1, Checksum, ChecksumLength);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwFieldString(&Writer, 3, &Package);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbEncodeEncCredPart(
    _In_ const KRB_CRED_INFO *Info,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(29));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwOpen(&Writer, DER_CONTEXT(0));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwOpen(&Writer, DER_SEQUENCE);

    KrbDerwOpen(&Writer, DER_CONTEXT(0));
    KrbWriteKey(&Writer, Info->Key);
    KrbDerwClose(&Writer);
    KrbDerwFieldString(&Writer, 1, Info->PRealm);
    KrbDerwOpen(&Writer, DER_CONTEXT(2));
    KrbWriteName(&Writer, Info->PName);
    KrbDerwClose(&Writer);
    KrbDerwOpen(&Writer, DER_CONTEXT(3));
    KrbDerwBits(&Writer, Info->Flags);
    KrbDerwClose(&Writer);
    KrbDerwFieldTime(&Writer, 4, &Info->AuthTime);
    KrbDerwFieldTime(&Writer, 5, &Info->StartTime);
    KrbDerwFieldTime(&Writer, 6, &Info->EndTime);
    if (Info->RenewTill.QuadPart != 0)
        KrbDerwFieldTime(&Writer, 7, &Info->RenewTill);
    KrbDerwFieldString(&Writer, 8, Info->SRealm);
    KrbDerwOpen(&Writer, DER_CONTEXT(9));
    KrbWriteName(&Writer, Info->SName);
    KrbDerwClose(&Writer);

    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbEncodeKrbCred(
    _In_ const KRB_DATA *Ticket,
    _In_ const KRB_ENC_DATA *EncPart,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(KRB_MSG_CRED));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwFieldInt(&Writer, 0, KRB_PVNO);
    KrbDerwFieldInt(&Writer, 1, KRB_MSG_CRED);
    KrbDerwOpen(&Writer, DER_CONTEXT(2));
    KrbDerwOpen(&Writer, DER_SEQUENCE);
    KrbDerwRaw(&Writer, Ticket->Data, Ticket->Length);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwOpen(&Writer, DER_CONTEXT(3));
    KrbWriteEncData(&Writer, EncPart);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbDecodeKrbCred(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_TICKET Ticket,
    _Out_ PKRB_ENC_DATA EncPart)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    KRB_DER Tickets;
    LONGLONG Value;

    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(KRB_MSG_CRED), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerFieldInt(&Seq, 0, &Value) ||
        !KrbDerFieldInt(&Seq, 1, &Value) ||
        Value != KRB_MSG_CRED ||
        !KrbDerField(&Seq, 2, &Field) ||
        !KrbDerRead(&Field, DER_SEQUENCE, &Tickets, NULL) ||
        !KrbReadTicketTlv(&Tickets, Ticket) ||
        !KrbDerField(&Seq, 3, &Field) ||
        !KrbReadEncData(&Field, EncPart))
    {
        return KRB_BAD_MESSAGE;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
KrbDecodeEncCredPart(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_KDC_REP Info,
    _Out_ PKRB_DATA PRealm,
    _Out_ PKRB_NAME PName)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Seq;
    KRB_DER Field;
    KRB_DER List;
    KRB_DER Entry;

    RtlZeroMemory(Info, sizeof(*Info));
    RtlZeroMemory(PRealm, sizeof(*PRealm));
    RtlZeroMemory(PName, sizeof(*PName));
    KrbDerInit(&Reader, Data);

    if (!KrbDerRead(&Reader, DER_APPLICATION(29), &App, NULL) ||
        !KrbDerRead(&App, DER_SEQUENCE, &Seq, NULL) ||
        !KrbDerField(&Seq, 0, &Field) ||
        !KrbDerRead(&Field, DER_SEQUENCE, &List, NULL) ||
        !KrbDerRead(&List, DER_SEQUENCE, &Entry, NULL) ||
        !KrbDerField(&Entry, 0, &Field) ||
        !KrbReadKey(&Field, &Info->Key))
    {
        return KRB_BAD_MESSAGE;
    }

    if (KrbDerPeek(&Entry, DER_CONTEXT(1)) && !KrbDerFieldString(&Entry, 1, PRealm))
        return KRB_BAD_MESSAGE;
    if (KrbDerField(&Entry, 2, &Field) && !KrbReadName(&Field, PName))
        return KRB_BAD_MESSAGE;
    if (KrbDerPeek(&Entry, DER_CONTEXT(3)) && !KrbDerFieldBits(&Entry, 3, &Info->Flags))
        return KRB_BAD_MESSAGE;
    if (KrbDerPeek(&Entry, DER_CONTEXT(4)))
        KrbDerFieldTime(&Entry, 4, &Info->AuthTime);
    if (KrbDerPeek(&Entry, DER_CONTEXT(5)))
        KrbDerFieldTime(&Entry, 5, &Info->StartTime);
    if (KrbDerPeek(&Entry, DER_CONTEXT(6)))
        KrbDerFieldTime(&Entry, 6, &Info->EndTime);
    if (KrbDerPeek(&Entry, DER_CONTEXT(7)))
        KrbDerFieldTime(&Entry, 7, &Info->RenewTill);
    if (KrbDerPeek(&Entry, DER_CONTEXT(8)))
        KrbDerFieldString(&Entry, 8, &Info->SRealm);
    if (KrbDerField(&Entry, 9, &Field) && !KrbReadName(&Field, &Info->SName))
        return KRB_BAD_MESSAGE;

    return STATUS_SUCCESS;
}


/* GSS FRAMING **************************************************************/

ULONG
KrbGssHeaderLength(
    _In_ ULONG InnerLength)
{
    ULONG Body = 2 + sizeof(KrbOid) + 2 + InnerLength;

    if (Body < 0x80)
        return 2 + 2 + sizeof(KrbOid) + 2;
    if (Body < 0x100)
        return 3 + 2 + sizeof(KrbOid) + 2;
    if (Body < 0x10000)
        return 4 + 2 + sizeof(KrbOid) + 2;
    return 5 + 2 + sizeof(KrbOid) + 2;
}


NTSTATUS
KrbWrapGss(
    _In_ USHORT TokenId,
    _In_ const KRB_DATA *Inner,
    _Out_ PKRB_DATA Out)
{
    KRB_DERW Writer;
    UCHAR Id[2];

    Id[0] = (UCHAR)(TokenId >> 8);
    Id[1] = (UCHAR)TokenId;

    KrbDerwInit(&Writer);
    KrbDerwOpen(&Writer, DER_APPLICATION(0));
    KrbDerwTlv(&Writer, DER_OID, KrbOid, sizeof(KrbOid));
    KrbDerwRaw(&Writer, Id, sizeof(Id));
    KrbDerwRaw(&Writer, Inner->Data, Inner->Length);
    KrbDerwClose(&Writer);
    return KrbDerwFinish(&Writer, Out);
}


NTSTATUS
KrbUnwrapGss(
    _In_ const KRB_DATA *Token,
    _Out_ PUSHORT TokenId,
    _Out_ PKRB_DATA Inner)
{
    KRB_DER Reader;
    KRB_DER App;
    KRB_DER Oid;

    KrbDerInit(&Reader, Token);

    if (!KrbDerRead(&Reader, DER_APPLICATION(0), &App, NULL) ||
        !KrbDerRead(&App, DER_OID, &Oid, NULL))
    {
        return KRB_BAD_MESSAGE;
    }

    if (!(Oid.Left == sizeof(KrbOid) && RtlEqualMemory(Oid.Ptr, KrbOid, sizeof(KrbOid))) &&
        !(Oid.Left == sizeof(KrbMsOid) && RtlEqualMemory(Oid.Ptr, KrbMsOid, sizeof(KrbMsOid))))
    {
        return SEC_E_UNSUPPORTED_FUNCTION;
    }

    if (App.Left < 2)
        return KRB_BAD_MESSAGE;

    *TokenId = (USHORT)((App.Ptr[0] << 8) | App.Ptr[1]);
    Inner->Data = (PUCHAR)App.Ptr + 2;
    Inner->Length = App.Left - 2;
    return STATUS_SUCCESS;
}
