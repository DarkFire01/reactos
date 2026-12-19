/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LsaCallAuthenticationPackage messages (klist and friends)
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

/* Ex3 cache flags as klist prints them */
#define KRB_EX3_PRIMARY         0x0001
#define KRB_EX3_DELEGATION      0x0002
#define KRB_EX3_S4U             0x0004

/* Private message numbers that sit above the public range */
#define KRB_MSG_PIN_KDC_PRIVATE     0x400
#define KRB_MSG_UNPIN_KDC_PRIVATE   0x401
#define KRB_MSG_TRANSFER_PRIVATE    0x402

/* Packs a reply: the first pass sizes it, the second fills it */
typedef struct _KRB_PACKER
{
    PUCHAR Local;
    PUCHAR Client;
    ULONG Offset;
} KRB_PACKER, *PKRB_PACKER;

typedef
NTSTATUS
(KRB_MESSAGE_HANDLER)(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength);

/* HELPERS ******************************************************************/

static
PVOID
KrbPackPut(
    _Inout_ PKRB_PACKER Packer,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length,
    _In_ ULONG Align)
{
    PVOID Where;

    Packer->Offset = (Packer->Offset + Align - 1) & ~(Align - 1);
    Where = Packer->Client + Packer->Offset;

    if (Packer->Local != NULL && Length != 0)
    {
        if (Data != NULL)
            RtlCopyMemory(Packer->Local + Packer->Offset, Data, Length);
        else
            RtlZeroMemory(Packer->Local + Packer->Offset, Length);
    }

    Packer->Offset += Length;
    return Length != 0 ? Where : NULL;
}


static
VOID
KrbPackString(
    _Inout_ PKRB_PACKER Packer,
    _In_ PCUNICODE_STRING Source,
    _Out_opt_ PUNICODE_STRING Target)
{
    PVOID Where = KrbPackPut(Packer, Source->Buffer, Source->Length, sizeof(WCHAR));

    if (Target != NULL)
    {
        Target->Length = Source->Length;
        Target->MaximumLength = Source->Length;
        Target->Buffer = Where;
    }
}


/* Local view of what was packed at a client address */
static
PVOID
KrbPackLocal(
    _In_ PKRB_PACKER Packer,
    _In_opt_ PVOID ClientAddress)
{
    if (Packer->Local == NULL || ClientAddress == NULL)
        return NULL;

    return Packer->Local + ((PUCHAR)ClientAddress - Packer->Client);
}


/* Allocates the client copy, runs Fill a second time and hands it out */
static
NTSTATUS
KrbPackFinish(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _Inout_ PKRB_PACKER Packer,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    NTSTATUS Status;

    Status = KrbLsa->CopyToClientBuffer(ClientRequest, Packer->Offset, Packer->Client, Packer->Local);
    if (!NT_SUCCESS(Status))
    {
        KrbLsa->FreeClientBuffer(ClientRequest, Packer->Client);
        return Status;
    }

    *Return = Packer->Client;
    *ReturnLength = Packer->Offset;
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbPackBegin(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ ULONG Size,
    _Out_ PKRB_PACKER Packer)
{
    NTSTATUS Status;

    RtlZeroMemory(Packer, sizeof(*Packer));

    Packer->Local = KrbAlloc(Size);
    if (Packer->Local == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbLsa->AllocateClientBuffer(ClientRequest, Size, (PVOID *)&Packer->Client);
    if (!NT_SUCCESS(Status))
    {
        KrbFree(Packer->Local);
        Packer->Local = NULL;
    }
    return Status;
}


/* Turns an offset or client pointer inside the submit buffer into a local one */
static
NTSTATUS
KrbRelocateString(
    _Inout_ PUNICODE_STRING String,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _In_ ULONG HeaderSize)
{
    ULONG_PTR Offset = (ULONG_PTR)String->Buffer;

    if (Offset == 0)
        return String->Length == 0 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;

    if (String->Length == 0)
    {
        String->Buffer = NULL;
        return STATUS_SUCCESS;
    }

    if (Offset >= (ULONG_PTR)ClientBase)
        Offset -= (ULONG_PTR)ClientBase;

    if (Offset == 0 || Offset > SubmitLength || Offset + String->Length > SubmitLength ||
        Offset < HeaderSize || (Offset & 1) != 0 || (String->Length & 1) != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    String->MaximumLength = String->Length;
    String->Buffer = (PWSTR)((PUCHAR)Submit + Offset);
    return STATUS_SUCCESS;
}


/* A non zero LUID in a request needs TCB */
static
NTSTATUS
KrbCallerLogonId(
    _In_ PLUID Requested,
    _Out_ PLUID Effective,
    _Out_opt_ PBOOLEAN HasTcb)
{
    SECPKG_CLIENT_INFO Info;
    NTSTATUS Status;

    Status = KrbLsa->GetClientInfo(&Info);
    if (!NT_SUCCESS(Status))
        return Status;

    if (HasTcb != NULL)
        *HasTcb = Info.HasTcbPrivilege;

    if (Requested->LowPart != 0 || Requested->HighPart != 0)
    {
        if (!Info.HasTcbPrivilege)
            return STATUS_PRIVILEGE_NOT_HELD;
        *Effective = *Requested;
    }
    else
    {
        *Effective = Info.LogonId;
    }

    return STATUS_SUCCESS;
}


static
BOOLEAN
KrbIsWowCaller(VOID)
{
    SECPKG_CALL_INFO Call;

    if (KrbLsa->GetCallInfo == NULL || !KrbLsa->GetCallInfo(&Call))
        return FALSE;

    return (Call.Attributes & SECPKG_CALL_WOWCLIENT) != 0;
}


static
ULONG
KrbEx3CacheFlags(
    _In_ PKRB_TICKET_ENTRY Ticket)
{
    ULONG Flags = 0;

    if (Ticket->CacheFlags & KRB_CACHE_PRIMARY_TGT)
        Flags |= KRB_EX3_PRIMARY;
    if (Ticket->CacheFlags & KRB_CACHE_S4U)
        Flags |= KRB_EX3_S4U;
    return Flags;
}


/* TGTs come first, then service tickets, then S4U tickets */
static
BOOLEAN
KrbTicketInPass(
    _In_ PKRB_TICKET_ENTRY Ticket,
    _In_ ULONG Pass)
{
    if (Pass == 0)
        return (Ticket->CacheFlags & KRB_CACHE_TGT) != 0;
    if (Pass == 1)
        return !(Ticket->CacheFlags & (KRB_CACHE_TGT | KRB_CACHE_S4U));
    return (Ticket->CacheFlags & KRB_CACHE_S4U) && !(Ticket->CacheFlags & KRB_CACHE_TGT);
}


/* TICKET CACHE QUERIES *****************************************************/

static
VOID
KrbPackCache(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ ULONG Level,
    _Inout_ PKRB_PACKER Packer,
    _Out_ PULONG Count)
{
    static const ULONG EntrySize[] =
    {
        sizeof(KERB_TICKET_CACHE_INFO),
        sizeof(KERB_TICKET_CACHE_INFO_EX),
        sizeof(KERB_TICKET_CACHE_INFO_EX2),
        sizeof(KERB_TICKET_CACHE_INFO_EX3),
    };
    PKERB_QUERY_TKT_CACHE_EX3_RESPONSE Header = (PVOID)Packer->Local;
    PUCHAR Array;
    PLIST_ENTRY Entry;
    ULONG Total = 0;
    ULONG Index = 0;
    ULONG Pass;

    for (Entry = Session->Tickets.Flink; Entry != &Session->Tickets; Entry = Entry->Flink)
        Total++;

    Packer->Offset = FIELD_OFFSET(KERB_QUERY_TKT_CACHE_EX3_RESPONSE, Tickets);
    Array = KrbPackLocal(Packer, KrbPackPut(Packer, NULL, Total * EntrySize[Level], sizeof(ULONG_PTR)));

    for (Pass = 0; Pass < 3; Pass++)
    {
        for (Entry = Session->Tickets.Flink; Entry != &Session->Tickets; Entry = Entry->Flink)
        {
            PKRB_TICKET_ENTRY Ticket = CONTAINING_RECORD(Entry, KRB_TICKET_ENTRY, Link);
            KERB_TICKET_CACHE_INFO_EX3 Info;

            if (!KrbTicketInPass(Ticket, Pass))
                continue;

            RtlZeroMemory(&Info, sizeof(Info));

            if (Level == 0)
            {
                PKERB_TICKET_CACHE_INFO Basic = (PVOID)&Info;

                KrbPackString(Packer, &Ticket->ServerName, &Basic->ServerName);
                KrbPackString(Packer, &Ticket->ServerRealm, &Basic->RealmName);
                Basic->StartTime = Ticket->StartTime;
                Basic->EndTime = Ticket->EndTime;
                Basic->RenewTime = Ticket->RenewUntil;
                Basic->EncryptionType = Ticket->TicketEType;
                Basic->TicketFlags = Ticket->TicketFlags;
            }
            else
            {
                KrbPackString(Packer, &Session->UserName, &Info.ClientName);
                KrbPackString(Packer, &Session->Realm, &Info.ClientRealm);
                KrbPackString(Packer, &Ticket->ServerName, &Info.ServerName);
                KrbPackString(Packer, &Ticket->ServerRealm, &Info.ServerRealm);
                Info.StartTime = Ticket->StartTime;
                Info.EndTime = Ticket->EndTime;
                Info.RenewTime = Ticket->RenewUntil;
                Info.EncryptionType = Ticket->TicketEType;
                Info.TicketFlags = Ticket->TicketFlags;
                Info.SessionKeyType = Ticket->SessionKey.EType;
                Info.BranchId = 0;
                Info.CacheFlags = KrbEx3CacheFlags(Ticket);
            }

            if (Array != NULL)
                RtlCopyMemory(Array + Index * EntrySize[Level], &Info, EntrySize[Level]);
            Index++;
        }
    }

    if (Header != NULL)
        Header->CountOfTickets = Total;
    *Count = Total;
}


static
NTSTATUS
KrbQueryCache(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ ULONG SubmitLength,
    _In_ ULONG Level,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    static const KERB_PROTOCOL_MESSAGE_TYPE Types[] =
    {
        KerbQueryTicketCacheMessage,
        KerbQueryTicketCacheExMessage,
        KerbQueryTicketCacheEx2Message,
        KerbQueryTicketCacheEx3Message,
    };
    PKERB_QUERY_TKT_CACHE_REQUEST Request = Submit;
    PKRB_LOGON_SESSION Session;
    KRB_PACKER Packer;
    LUID LogonId;
    ULONG Count;
    NTSTATUS Status;

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    if (KrbIsWowCaller())
        return STATUS_NOT_SUPPORTED;

    Status = KrbCallerLogonId(&Request->LogonId, &LogonId, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
        return STATUS_NO_SUCH_LOGON_SESSION;

    RtlEnterCriticalSection(&KrbLock);

    RtlZeroMemory(&Packer, sizeof(Packer));
    KrbPackCache(Session, Level, &Packer, &Count);

    Status = KrbPackBegin(ClientRequest, Packer.Offset, &Packer);
    if (NT_SUCCESS(Status))
    {
        PKERB_QUERY_TKT_CACHE_RESPONSE Header = (PVOID)Packer.Local;

        Header->MessageType = Types[Level];
        KrbPackCache(Session, Level, &Packer, &Count);
    }

    RtlLeaveCriticalSection(&KrbLock);
    KrbReleaseSession(Session);

    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbPackFinish(ClientRequest, &Packer, Return, ReturnLength);
    KrbFree(Packer.Local);
    return Status;
}


static
NTSTATUS
KrbMsgQueryCache(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(ClientBase);
    return KrbQueryCache(ClientRequest, Submit, SubmitLength, 0, Return, ReturnLength);
}


static
NTSTATUS
KrbMsgQueryCacheEx(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(ClientBase);
    return KrbQueryCache(ClientRequest, Submit, SubmitLength, 1, Return, ReturnLength);
}


static
NTSTATUS
KrbMsgQueryCacheEx2(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(ClientBase);
    return KrbQueryCache(ClientRequest, Submit, SubmitLength, 2, Return, ReturnLength);
}


static
NTSTATUS
KrbMsgQueryCacheEx3(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(ClientBase);
    return KrbQueryCache(ClientRequest, Submit, SubmitLength, 3, Return, ReturnLength);
}


/* TICKET RETRIEVAL *********************************************************/

static
VOID
KrbPackExternalName(
    _Inout_ PKRB_PACKER Packer,
    _In_ PCUNICODE_STRING Name,
    _In_ LONG NameType,
    _Out_ PKERB_EXTERNAL_NAME *Target)
{
    PKERB_EXTERNAL_NAME Local;
    USHORT Parts = 1;
    USHORT Start = 0;
    USHORT Index;
    USHORT Chars = Name->Length / sizeof(WCHAR);
    USHORT Part = 0;

    for (Index = 0; Index < Chars; Index++)
    {
        if (Name->Buffer[Index] == L'/')
            Parts++;
    }

    *Target = KrbPackPut(Packer,
                         NULL,
                         FIELD_OFFSET(KERB_EXTERNAL_NAME, Names) + Parts * sizeof(UNICODE_STRING),
                         sizeof(ULONG_PTR));
    Local = KrbPackLocal(Packer, *Target);
    if (Local != NULL)
    {
        Local->NameType = (SHORT)NameType;
        Local->NameCount = Parts;
    }

    for (Index = 0; Index <= Chars; Index++)
    {
        UNICODE_STRING Piece;

        if (Index < Chars && Name->Buffer[Index] != L'/')
            continue;

        Piece.Buffer = Name->Buffer + Start;
        Piece.Length = (USHORT)((Index - Start) * sizeof(WCHAR));
        Piece.MaximumLength = Piece.Length;
        KrbPackString(Packer, &Piece, Local != NULL ? &Local->Names[Part] : NULL);
        Part++;
        Start = Index + 1;
    }
}


static
VOID
KrbPackExternalTicket(
    _In_ PKRB_TICKET_ENTRY Ticket,
    _In_opt_ const KRB_DATA *Encoded,
    _In_ BOOLEAN WithKey,
    _Inout_ PKRB_PACKER Packer)
{
    PKERB_EXTERNAL_TICKET External;
    KERB_EXTERNAL_TICKET Fields;
    PCUNICODE_STRING AltRealm;

    RtlZeroMemory(&Fields, sizeof(Fields));
    Packer->Offset = 0;
    External = KrbPackLocal(Packer, KrbPackPut(Packer, NULL, sizeof(*External), sizeof(ULONG_PTR)));

    KrbPackExternalName(Packer, &Ticket->ServerName, Ticket->ServerNameType, &Fields.ServiceName);
    KrbPackExternalName(Packer,
                        Ticket->TargetName.Length ? &Ticket->TargetName : &Ticket->ServerName,
                        Ticket->ServerNameType,
                        &Fields.TargetName);
    KrbPackExternalName(Packer, &Ticket->ClientName, Ticket->ClientNameType, &Fields.ClientName);

    AltRealm = Ticket->AltTargetRealm.Length ? &Ticket->AltTargetRealm : &Ticket->ClientRealm;
    KrbPackString(Packer, &Ticket->ServerRealm, &Fields.DomainName);
    KrbPackString(Packer,
                  Ticket->TargetRealm.Length ? &Ticket->TargetRealm : &Ticket->ServerRealm,
                  &Fields.TargetDomainName);
    KrbPackString(Packer, AltRealm, &Fields.AltTargetDomainName);

    /* A hidden key keeps its type and length, the bytes stay zero */
    Fields.SessionKey.KeyType = Ticket->SessionKey.EType;
    Fields.SessionKey.Length = Ticket->SessionKey.Length;
    Fields.SessionKey.Value = KrbPackPut(Packer,
                                         WithKey ? Ticket->SessionKey.Value : NULL,
                                         Ticket->SessionKey.Length,
                                         sizeof(UCHAR));

    Fields.TicketFlags = Ticket->TicketFlags;
    Fields.StartTime = Ticket->StartTime;
    Fields.EndTime = Ticket->EndTime;
    Fields.RenewUntil = Ticket->RenewUntil;
    Fields.TimeSkew.QuadPart = KrbClockOffset;

    if (Encoded != NULL)
    {
        Fields.EncodedTicketSize = Encoded->Length;
        Fields.EncodedTicket = KrbPackPut(Packer, Encoded->Data, Encoded->Length, sizeof(UCHAR));
    }
    else
    {
        Fields.EncodedTicketSize = Ticket->TicketLength;
        Fields.EncodedTicket = KrbPackPut(Packer, Ticket->Ticket, Ticket->TicketLength, sizeof(UCHAR));
    }

    if (External != NULL)
        *External = Fields;
}


static
NTSTATUS
KrbReturnExternalTicket(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PKRB_TICKET_ENTRY Ticket,
    _In_ BOOLEAN AsKrbCred,
    _In_ BOOLEAN WithKey,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    KRB_DATA Cred = {0, NULL};
    KRB_PACKER Packer;
    NTSTATUS Status;

    if (AsKrbCred)
    {
        Status = KrbTicketToKrbCred(Ticket, NULL, &Cred);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    RtlZeroMemory(&Packer, sizeof(Packer));
    KrbPackExternalTicket(Ticket, AsKrbCred ? &Cred : NULL, WithKey, &Packer);

    Status = KrbPackBegin(ClientRequest, Packer.Offset, &Packer);
    if (NT_SUCCESS(Status))
    {
        KrbPackExternalTicket(Ticket, AsKrbCred ? &Cred : NULL, WithKey, &Packer);
        Status = KrbPackFinish(ClientRequest, &Packer, Return, ReturnLength);
        RtlSecureZeroMemory(Packer.Local, Packer.Offset);
        KrbFree(Packer.Local);
    }

    KrbFreeData(&Cred);
    return Status;
}


static
NTSTATUS
KrbMsgRetrieveTicket(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_QUERY_TKT_CACHE_REQUEST Request = Submit;
    PKRB_LOGON_SESSION Session;
    PKRB_TICKET_ENTRY Tgt;
    BOOLEAN HasTcb;
    LUID LogonId;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ClientBase);

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    Status = KrbCallerLogonId(&Request->LogonId, &LogonId, &HasTcb);
    if (!NT_SUCCESS(Status))
        return Status;

    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
        return STATUS_NO_SUCH_LOGON_SESSION;

    Tgt = KrbFindTicket(Session, NULL, NULL, KRB_CACHE_PRIMARY_TGT);
    if (Tgt == NULL)
    {
        KrbReleaseSession(Session);
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    Status = KrbReturnExternalTicket(ClientRequest,
                                     Tgt,
                                     FALSE,
                                     HasTcb || KrbParams.AllowTgtSessionKey != 0,
                                     Return,
                                     ReturnLength);
    KrbReleaseTicket(Tgt);
    KrbReleaseSession(Session);
    return Status;
}


static
BOOLEAN
KrbIsOwnTgtName(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PCUNICODE_STRING Target)
{
    UNICODE_STRING Prefix = RTL_CONSTANT_STRING(L"krbtgt/");
    UNICODE_STRING Realm;

    if (!RtlPrefixUnicodeString(&Prefix, Target, TRUE))
        return FALSE;

    Realm.Buffer = Target->Buffer + Prefix.Length / sizeof(WCHAR);
    Realm.Length = Target->Length - Prefix.Length;
    Realm.MaximumLength = Realm.Length;
    return RtlEqualUnicodeString(&Realm, &Session->Realm, TRUE);
}


static
NTSTATUS
KrbMsgRetrieveEncodedTicket(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_RETRIEVE_TKT_REQUEST Request = Submit;
    PKRB_LOGON_SESSION Session;
    PKRB_TICKET_ENTRY Ticket = NULL;
    ULONG Options;
    BOOLEAN HasTcb;
    BOOLEAN WithKey;
    LUID LogonId;
    NTSTATUS Status;

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    if (KrbIsWowCaller())
        return STATUS_NOT_SUPPORTED;

    Status = KrbRelocateString(&Request->TargetName, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (!NT_SUCCESS(Status))
        return Status;

    /* Credential handle lookups need lsasrv help we do not have yet */
    Options = Request->CacheOptions;
    if (Options & KERB_RETRIEVE_TICKET_USE_CREDHANDLE)
        return STATUS_NOT_SUPPORTED;

    Status = KrbCallerLogonId(&Request->LogonId, &LogonId, &HasTcb);
    if (!NT_SUCCESS(Status))
        return Status;

    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
        return STATUS_NO_SUCH_LOGON_SESSION;

    if (Options & KERB_RETRIEVE_TICKET_MAX_LIFETIME)
        Options = (Options & ~KERB_RETRIEVE_TICKET_USE_CACHE_ONLY) | KERB_RETRIEVE_TICKET_CACHE_TICKET;
    if ((Options & KERB_RETRIEVE_TICKET_CACHE_TICKET) && (Options & KERB_RETRIEVE_TICKET_DONT_USE_CACHE))
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Quit;
    }

    if (!(Options & (KERB_RETRIEVE_TICKET_DONT_USE_CACHE | KERB_RETRIEVE_TICKET_MAX_LIFETIME)))
    {
        Ticket = KrbFindTicket(Session, &Request->TargetName, NULL, 0);

        /* The cached ticket must carry the flags and etype asked for */
        if (Ticket != NULL &&
            ((Ticket->TicketFlags & Request->TicketFlags) != Request->TicketFlags ||
             (Request->EncryptionType != KERB_ETYPE_DEFAULT && Ticket->TicketEType != Request->EncryptionType)))
        {
            KrbReleaseTicket(Ticket);
            Ticket = NULL;
        }
    }

    if (Ticket == NULL)
    {
        if (Options & KERB_RETRIEVE_TICKET_USE_CACHE_ONLY)
        {
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto Quit;
        }

        if (Options & KERB_RETRIEVE_TICKET_DONT_USE_CACHE)
            KrbPurgeTickets(Session, &Request->TargetName, NULL);

        if (KrbIsOwnTgtName(Session, &Request->TargetName))
            Status = KrbGetTgt(Session, &Ticket);
        else
            Status = KrbGetServiceTicket(Session, &Request->TargetName, Request->TicketFlags, &Ticket);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    /* Service ticket keys are always handed out, TGT keys only to TCB */
    WithKey = !(Ticket->CacheFlags & KRB_CACHE_TGT) || HasTcb || KrbParams.AllowTgtSessionKey != 0;

    Status = KrbReturnExternalTicket(ClientRequest,
                                     Ticket,
                                     (Options & KERB_RETRIEVE_TICKET_AS_KERB_CRED) != 0,
                                     WithKey,
                                     Return,
                                     ReturnLength);

Quit:
    KrbReleaseTicket(Ticket);
    KrbReleaseSession(Session);
    return Status;
}


/* PURGE AND SUBMIT *********************************************************/

static
NTSTATUS
KrbMsgPurgeTicket(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_PURGE_TKT_CACHE_REQUEST Request = Submit;
    PKRB_LOGON_SESSION Session;
    LUID LogonId;
    ULONG Purged;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    if (SubmitLength < sizeof(*Request) || KrbIsWowCaller())
        return STATUS_INVALID_PARAMETER;

    Status = KrbRelocateString(&Request->ServerName, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbRelocateString(&Request->RealmName, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbCallerLogonId(&Request->LogonId, &LogonId, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
        return STATUS_NO_SUCH_LOGON_SESSION;

    Purged = KrbPurgeTickets(Session, &Request->ServerName, &Request->RealmName);
    KrbReleaseSession(Session);

    if (Purged == 0 && (Request->ServerName.Length != 0 || Request->RealmName.Length != 0))
        return STATUS_OBJECT_NAME_NOT_FOUND;

    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbMsgPurgeTicketEx(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_PURGE_TKT_CACHE_EX_REQUEST Request = Submit;
    PKERB_TICKET_CACHE_INFO_EX Template;
    PKRB_LOGON_SESSION Session;
    LUID LogonId;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    if (SubmitLength < sizeof(*Request) || KrbIsWowCaller())
        return STATUS_INVALID_PARAMETER;

    Template = &Request->TicketTemplate;
    Status = KrbRelocateString(&Template->ClientName, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbRelocateString(&Template->ClientRealm, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbRelocateString(&Template->ServerName, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbRelocateString(&Template->ServerRealm, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbCallerLogonId(&Request->LogonId, &LogonId, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
        return STATUS_NO_SUCH_LOGON_SESSION;

    if (Request->Flags & KERB_PURGE_ALL_TICKETS)
        KrbPurgeTickets(Session, NULL, NULL);
    else
        KrbPurgeTickets(Session, &Template->ServerName, &Template->ServerRealm);

    KrbReleaseSession(Session);
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbMsgSubmitTicket(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_SUBMIT_TKT_REQUEST Request = Submit;
    PKRB_LOGON_SESSION Session;
    PKRB_TICKET_ENTRY Ticket;
    KRB_KEY Key;
    KRB_DATA Cred;
    LUID LogonId;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(ClientBase);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    if (SubmitLength < sizeof(*Request) || KrbIsWowCaller())
        return STATUS_INVALID_PARAMETER;

    if (Request->KerbCredSize == 0 ||
        Request->KerbCredOffset > SubmitLength ||
        Request->KerbCredSize > SubmitLength - Request->KerbCredOffset ||
        Request->Key.Length > KRB_MAX_KEY_SIZE ||
        (Request->Key.Length != 0 &&
         (Request->Key.Offset > SubmitLength || Request->Key.Length > SubmitLength - Request->Key.Offset)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = KrbCallerLogonId(&Request->LogonId, &LogonId, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Key, sizeof(Key));
    if (Request->Key.Length != 0)
    {
        Key.EType = Request->Key.KeyType;
        Key.Length = Request->Key.Length;
        RtlCopyMemory(Key.Value, (PUCHAR)Submit + Request->Key.Offset, Key.Length);
    }

    Cred.Data = (PUCHAR)Submit + Request->KerbCredOffset;
    Cred.Length = Request->KerbCredSize;
    Status = KrbTicketFromKrbCred(&Cred, Key.Length ? &Key : NULL, NULL, &Ticket);
    RtlSecureZeroMemory(&Key, sizeof(Key));
    if (!NT_SUCCESS(Status))
        return Status;

    /* Logons Kerberos did not do still take submitted tickets */
    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
    {
        Status = KrbCreateSession(&LogonId, &Ticket->ClientName, &Ticket->ClientRealm, NULL,
                                  KRB_SESSION_NO_TGT, &Session);
        if (!NT_SUCCESS(Status))
        {
            KrbReleaseTicket(Ticket);
            return Status;
        }
    }

    Ticket->CacheFlags |= KRB_CACHE_SUBMITTED;
    if ((Ticket->CacheFlags & KRB_CACHE_TGT) &&
        RtlEqualUnicodeString(&Ticket->ServerRealm, &Ticket->ClientRealm, TRUE))
    {
        Ticket->CacheFlags |= KRB_CACHE_PRIMARY_TGT;
        KrbPurgeTickets(Session, &Ticket->ServerName, &Ticket->ServerRealm);
    }

    KrbCacheTicket(Session, Ticket);
    KrbReleaseTicket(Ticket);
    KrbReleaseSession(Session);
    return STATUS_SUCCESS;
}


/* KDC BINDINGS *************************************************************/

static
NTSTATUS
KrbAddBinding(
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _In_ ULONG HeaderSize,
    _Inout_ PUNICODE_STRING Realm,
    _Inout_ PUNICODE_STRING Kdc,
    _In_ ULONG AddressType,
    _In_ ULONG DcFlags)
{
    SECPKG_CLIENT_INFO Info;
    NTSTATUS Status;

    if (SubmitLength < HeaderSize || KrbIsWowCaller())
        return STATUS_INVALID_PARAMETER;

    Status = KrbRelocateString(Realm, Submit, ClientBase, SubmitLength, HeaderSize);
    if (NT_SUCCESS(Status))
        Status = KrbRelocateString(Kdc, Submit, ClientBase, SubmitLength, HeaderSize);
    if (NT_SUCCESS(Status))
        Status = KrbLsa->GetClientInfo(&Info);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Info.HasTcbPrivilege)
        return STATUS_PRIVILEGE_NOT_HELD;

    return KrbAddBindingCacheEntry(Realm, Kdc, AddressType, 0, DcFlags, 0);
}


static
NTSTATUS
KrbMsgAddBinding(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_ADD_BINDING_CACHE_ENTRY_REQUEST Request = Submit;

    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    return KrbAddBinding(Submit, ClientBase, SubmitLength, sizeof(*Request),
                         &Request->RealmName, &Request->KdcAddress, Request->AddressType, 0);
}


static
NTSTATUS
KrbMsgAddBindingEx(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_ADD_BINDING_CACHE_ENTRY_EX_REQUEST Request = Submit;

    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    return KrbAddBinding(Submit, ClientBase, SubmitLength, sizeof(*Request),
                         &Request->RealmName, &Request->KdcAddress, Request->AddressType, Request->DcFlags);
}


static
NTSTATUS
KrbMsgQueryBinding(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(Submit);
    UNREFERENCED_PARAMETER(ClientBase);
    UNREFERENCED_PARAMETER(SubmitLength);

    if (KrbIsWowCaller())
        return STATUS_NOT_SUPPORTED;

    return KrbQueryBindingCache((PKERB_QUERY_BINDING_CACHE_RESPONSE *)Return, ReturnLength, ClientRequest);
}


static
NTSTATUS
KrbMsgPurgeBinding(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Submit);
    UNREFERENCED_PARAMETER(ClientBase);
    UNREFERENCED_PARAMETER(SubmitLength);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    KrbPurgeBindingCache(FALSE);
    return STATUS_SUCCESS;
}


/* Realm and KDC strings at the same spots as the binding request */
typedef struct _KRB_PIN_REQUEST
{
    KERB_PROTOCOL_MESSAGE_TYPE MessageType;
    UNICODE_STRING Realm;
    UNICODE_STRING KdcAddress;
    ULONG DcFlags;
} KRB_PIN_REQUEST, *PKRB_PIN_REQUEST;

static
NTSTATUS
KrbMsgPinKdc(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKRB_PIN_REQUEST Request = Submit;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    if (KrbIsWowCaller())
        return STATUS_NOT_SUPPORTED;
    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    Status = KrbRelocateString(&Request->Realm, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (NT_SUCCESS(Status))
        Status = KrbRelocateString(&Request->KdcAddress, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (!NT_SUCCESS(Status))
        return Status;

    return KrbPinKdc(&Request->Realm, &Request->KdcAddress, Request->DcFlags);
}


static
NTSTATUS
KrbMsgUnpinAllKdcs(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    UNREFERENCED_PARAMETER(ClientRequest);
    UNREFERENCED_PARAMETER(Submit);
    UNREFERENCED_PARAMETER(ClientBase);
    UNREFERENCED_PARAMETER(SubmitLength);
    UNREFERENCED_PARAMETER(Return);
    UNREFERENCED_PARAMETER(ReturnLength);

    if (KrbIsWowCaller())
        return STATUS_NOT_SUPPORTED;

    KrbPurgeBindingCache(TRUE);
    return STATUS_SUCCESS;
}


/* EMPTY CACHES AND POLICY **************************************************/

static
NTSTATUS
KrbReturnFixed(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(Size) PVOID Reply,
    _In_ ULONG Size,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PVOID Client = NULL;
    NTSTATUS Status;

    Status = KrbLsa->AllocateClientBuffer(ClientRequest, Size, &Client);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbLsa->CopyToClientBuffer(ClientRequest, Size, Client, Reply);
    if (!NT_SUCCESS(Status))
    {
        KrbLsa->FreeClientBuffer(ClientRequest, Client);
        return Status;
    }

    *Return = Client;
    *ReturnLength = Size;
    return STATUS_SUCCESS;
}


/* No KDC proxy is ever used, so its cache stays empty */
static
NTSTATUS
KrbMsgQueryKdcProxy(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    KERB_QUERY_KDC_PROXY_CACHE_RESPONSE Reply;

    UNREFERENCED_PARAMETER(Submit);
    UNREFERENCED_PARAMETER(ClientBase);

    if (SubmitLength < sizeof(KERB_QUERY_KDC_PROXY_CACHE_REQUEST))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.MessageType = KerbQueryKdcProxyCacheMessage;
    return KrbReturnFixed(ClientRequest, &Reply, sizeof(Reply), Return, ReturnLength);
}


static
NTSTATUS
KrbMsgPurgeKdcProxy(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    KERB_PURGE_KDC_PROXY_CACHE_RESPONSE Reply;

    UNREFERENCED_PARAMETER(Submit);
    UNREFERENCED_PARAMETER(ClientBase);

    if (SubmitLength < sizeof(KERB_PURGE_KDC_PROXY_CACHE_REQUEST))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.MessageType = KerbPurgeKdcProxyCacheMessage;
    return KrbReturnFixed(ClientRequest, &Reply, sizeof(Reply), Return, ReturnLength);
}


/* S4U2Proxy results are not cached on their own */
static
NTSTATUS
KrbMsgQueryS4U2Proxy(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_QUERY_S4U2PROXY_CACHE_REQUEST Request = Submit;
    KERB_QUERY_S4U2PROXY_CACHE_RESPONSE Reply;
    PKRB_LOGON_SESSION Session;
    LUID LogonId;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ClientBase);

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    Status = KrbCallerLogonId(&Request->LogonId, &LogonId, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Session = KrbReferenceSession(&LogonId);
    if (Session == NULL)
        return STATUS_NO_SUCH_LOGON_SESSION;
    KrbReleaseSession(Session);

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.MessageType = KerbQueryS4U2ProxyCacheMessage;
    return KrbReturnFixed(ClientRequest, &Reply, sizeof(Reply), Return, ReturnLength);
}


static
NTSTATUS
KrbMsgRefreshPolicy(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_REFRESH_POLICY_REQUEST Request = Submit;
    KERB_REFRESH_POLICY_RESPONSE Reply;

    UNREFERENCED_PARAMETER(ClientBase);

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.MessageType = KerbRefreshPolicyMessage;

    if (Request->Flags & KERB_REFRESH_POLICY_KERBEROS)
    {
        KrbReadParameters();
        Reply.Flags |= KERB_REFRESH_POLICY_KERBEROS;
    }

    /* There is no local KDC to refresh */
    return KrbReturnFixed(ClientRequest, &Reply, sizeof(Reply), Return, ReturnLength);
}


static
NTSTATUS
KrbMsgQueryDomainPolicies(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PVOID Submit,
    _In_ PVOID ClientBase,
    _In_ ULONG SubmitLength,
    _Out_ PVOID *Return,
    _Out_ PULONG ReturnLength)
{
    PKERB_QUERY_DOMAIN_EXTENDED_POLICIES_REQUEST Request = Submit;
    KERB_QUERY_DOMAIN_EXTENDED_POLICIES_RESPONSE Reply;
    NTSTATUS Status;

    if (SubmitLength < sizeof(*Request))
        return STATUS_INVALID_PARAMETER;

    Status = KrbRelocateString(&Request->DomainName, Submit, ClientBase, SubmitLength, sizeof(*Request));
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.MessageType = KerbQueryDomainExtendedPoliciesMessage;
    return KrbReturnFixed(ClientRequest, &Reply, sizeof(Reply), Return, ReturnLength);
}


/* DISPATCH *****************************************************************/

static
KRB_MESSAGE_HANDLER *
KrbFindHandler(
    _In_ ULONG Message,
    _Out_ PBOOLEAN Known)
{
    *Known = TRUE;

    switch (Message)
    {
        case KerbQueryTicketCacheMessage:           return KrbMsgQueryCache;
        case KerbRetrieveTicketMessage:             return KrbMsgRetrieveTicket;
        case KerbPurgeTicketCacheMessage:           return KrbMsgPurgeTicket;
        case KerbRetrieveEncodedTicketMessage:      return KrbMsgRetrieveEncodedTicket;
        case KerbAddBindingCacheEntryMessage:       return KrbMsgAddBinding;
        case KerbQueryTicketCacheExMessage:         return KrbMsgQueryCacheEx;
        case KerbPurgeTicketCacheExMessage:         return KrbMsgPurgeTicketEx;
        case KerbQueryTicketCacheEx2Message:        return KrbMsgQueryCacheEx2;
        case KerbSubmitTicketMessage:               return KrbMsgSubmitTicket;
        case KerbQueryKdcProxyCacheMessage:         return KrbMsgQueryKdcProxy;
        case KerbPurgeKdcProxyCacheMessage:         return KrbMsgPurgeKdcProxy;
        case KerbQueryTicketCacheEx3Message:        return KrbMsgQueryCacheEx3;
        case KerbAddBindingCacheEntryExMessage:     return KrbMsgAddBindingEx;
        case KerbQueryBindingCacheMessage:          return KrbMsgQueryBinding;
        case KerbPurgeBindingCacheMessage:          return KrbMsgPurgeBinding;
        case KerbPinKdcMessage:
        case KRB_MSG_PIN_KDC_PRIVATE:               return KrbMsgPinKdc;
        case KerbUnpinAllKdcsMessage:
        case KRB_MSG_UNPIN_KDC_PRIVATE:             return KrbMsgUnpinAllKdcs;
        case KerbQueryDomainExtendedPoliciesMessage: return KrbMsgQueryDomainPolicies;
        case KerbQueryS4U2ProxyCacheMessage:        return KrbMsgQueryS4U2Proxy;
        case KerbRefreshPolicyMessage:              return KrbMsgRefreshPolicy;
        default:
            break;
    }

    /* Real messages we do not carry out yet */
    *Known = Message <= KerbNlChangeMachinePasswordMessage || Message == KRB_MSG_TRANSFER_PRIVATE;
    return NULL;
}


NTSTATUS
NTAPI
KrbCallPackage(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    KRB_MESSAGE_HANDLER *Handler;
    BOOLEAN Known;
    ULONG Message;

    if (SubmitBufferLength < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    Message = *(PULONG)ProtocolSubmitBuffer;
    TRACE("KrbCallPackage(%lu)\n", Message);

    Handler = KrbFindHandler(Message, &Known);
    if (!Known)
        return STATUS_INVALID_PARAMETER;

    *ProtocolReturnBuffer = NULL;
    *ReturnBufferLength = 0;

    if (!KrbInLsa)
        return STATUS_INVALID_SERVER_STATE;

    if (Handler == NULL)
    {
        *ProtocolStatus = STATUS_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    *ProtocolStatus = Handler(ClientRequest,
                              ProtocolSubmitBuffer,
                              ClientBufferBase,
                              SubmitBufferLength,
                              ProtocolReturnBuffer,
                              ReturnBufferLength);
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
KrbCallPackageUntrusted(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    ULONG Message;

    if (SubmitBufferLength < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    /* Machine password changes and network ticket logons stay trusted only */
    Message = *(PULONG)ProtocolSubmitBuffer;
    if (Message > KerbNlChangeMachinePasswordMessage)
    {
        if (Message < KRB_MSG_PIN_KDC_PRIVATE || Message > KRB_MSG_TRANSFER_PRIVATE)
            return STATUS_INVALID_PARAMETER;
    }
    else if (Message == KerbChangeMachinePasswordMessage || Message == KerbNetworkTicketLogonMessage)
    {
        return STATUS_ACCESS_DENIED;
    }

    return KrbCallPackage(ClientRequest,
                          ProtocolSubmitBuffer,
                          ClientBufferBase,
                          SubmitBufferLength,
                          ProtocolReturnBuffer,
                          ReturnBufferLength,
                          ProtocolStatus);
}


NTSTATUS
NTAPI
KrbCallPackagePassthrough(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    ULONG Message;

    if (SubmitBufferLength < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    Message = *(PULONG)ProtocolSubmitBuffer;
    if (Message > KerbNlChangeMachinePasswordMessage)
        return STATUS_INVALID_PARAMETER;

    /* Only PAC verification and network ticket logons come from other machines */
    if (Message != KerbVerifyPacMessage && Message != KerbNetworkTicketLogonMessage)
        return STATUS_ACCESS_DENIED;

    return KrbCallPackage(ClientRequest,
                          ProtocolSubmitBuffer,
                          ClientBufferBase,
                          SubmitBufferLength,
                          ProtocolReturnBuffer,
                          ReturnBufferLength,
                          ProtocolStatus);
}
