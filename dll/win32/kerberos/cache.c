/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Logon sessions, ticket cache and replay cache
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

static LIST_ENTRY KrbSessions = {&KrbSessions, &KrbSessions};
static LIST_ENTRY KrbReplays = {&KrbReplays, &KrbReplays};
static PKRB_LOGON_SESSION KrbMachineSession;
static ULONG KrbReplayCount;

#define KRB_MAX_REPLAYS     10000

/* SESSIONS *****************************************************************/

static
VOID
KrbFreeSession(
    _In_ PKRB_LOGON_SESSION Session)
{
    while (!IsListEmpty(&Session->Tickets))
    {
        PKRB_TICKET_ENTRY Ticket = CONTAINING_RECORD(RemoveHeadList(&Session->Tickets),
                                                     KRB_TICKET_ENTRY,
                                                     Link);
        InitializeListHead(&Ticket->Link);
        KrbReleaseTicket(Ticket);
    }

    KrbReleaseTicket(Session->Evidence);
    if (Session->ServiceSession != NULL)
        KrbReleaseSession(Session->ServiceSession);

    KrbFreeString(&Session->UserName);
    KrbFreeString(&Session->Realm);
    KrbFreeString(&Session->Password);
    KrbFreeData(&Session->Salt);
    RtlSecureZeroMemory(Session->Keys, sizeof(Session->Keys));
    KrbFree(Session);
}


NTSTATUS
KrbCreateSession(
    _In_ PLUID LogonId,
    _In_ PCUNICODE_STRING UserName,
    _In_ PCUNICODE_STRING Realm,
    _In_opt_ PCUNICODE_STRING Password,
    _In_ ULONG Flags,
    _Out_ PKRB_LOGON_SESSION *Session)
{
    PKRB_LOGON_SESSION New;
    NTSTATUS Status;

    *Session = NULL;

    New = KrbAlloc(sizeof(*New));
    if (New == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    New->RefCount = 1;
    New->LogonId = *LogonId;
    New->Flags = Flags;
    InitializeListHead(&New->Tickets);
    InitializeListHead(&New->Extra);
    InitializeListHead(&New->Link);

    Status = KrbDupString(&New->UserName, UserName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&New->Realm, Realm);
    if (NT_SUCCESS(Status) && Password != NULL)
    {
        Status = KrbDupString(&New->Password, Password);
        New->Flags |= KRB_SESSION_PASSWORD;
    }

    if (!NT_SUCCESS(Status))
    {
        KrbFreeSession(New);
        return Status;
    }

    KrbUpcaseString(&New->Realm);

    if (!(Flags & KRB_SESSION_PRIVATE))
    {
        PLIST_ENTRY Entry;

        RtlEnterCriticalSection(&KrbLock);

        /* A new logon replaces whatever the LUID had before */
        for (Entry = KrbSessions.Flink; Entry != &KrbSessions; Entry = Entry->Flink)
        {
            PKRB_LOGON_SESSION Old = CONTAINING_RECORD(Entry, KRB_LOGON_SESSION, Link);

            if (RtlEqualLuid(&Old->LogonId, LogonId))
            {
                RemoveEntryList(&Old->Link);
                InitializeListHead(&Old->Link);
                if (InterlockedDecrement(&Old->RefCount) == 0)
                    KrbFreeSession(Old);
                break;
            }
        }

        New->RefCount++;
        InsertTailList(&KrbSessions, &New->Link);
        RtlLeaveCriticalSection(&KrbLock);
    }

    *Session = New;
    return STATUS_SUCCESS;
}


PKRB_LOGON_SESSION
KrbReferenceSession(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY Entry;
    PKRB_LOGON_SESSION Found = NULL;

    RtlEnterCriticalSection(&KrbLock);
    for (Entry = KrbSessions.Flink; Entry != &KrbSessions; Entry = Entry->Flink)
    {
        PKRB_LOGON_SESSION Session = CONTAINING_RECORD(Entry, KRB_LOGON_SESSION, Link);

        if (RtlEqualLuid(&Session->LogonId, LogonId))
        {
            InterlockedIncrement(&Session->RefCount);
            Found = Session;
            break;
        }
    }
    RtlLeaveCriticalSection(&KrbLock);

    /* SYSTEM and NETWORK SERVICE talk to the network as the machine */
    if (Found == NULL && LogonId->HighPart == 0 &&
        (LogonId->LowPart == KRB_SYSTEM_LUID || LogonId->LowPart == KRB_NETWORK_SERVICE_LUID))
    {
        Found = KrbGetMachineSession();
    }

    return Found;
}


VOID
KrbReleaseSession(
    _In_ PKRB_LOGON_SESSION Session)
{
    if (InterlockedDecrement(&Session->RefCount) == 0)
        KrbFreeSession(Session);
}


VOID
KrbRemoveSession(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY Entry;
    PKRB_LOGON_SESSION Found = NULL;

    RtlEnterCriticalSection(&KrbLock);
    for (Entry = KrbSessions.Flink; Entry != &KrbSessions; Entry = Entry->Flink)
    {
        PKRB_LOGON_SESSION Session = CONTAINING_RECORD(Entry, KRB_LOGON_SESSION, Link);

        if (RtlEqualLuid(&Session->LogonId, LogonId))
        {
            RemoveEntryList(&Session->Link);
            InitializeListHead(&Session->Link);
            Found = Session;
            break;
        }
    }
    RtlLeaveCriticalSection(&KrbLock);

    if (Found != NULL)
        KrbReleaseSession(Found);
}


/* The machine account session, built from $MACHINE.ACC on first use */
PKRB_LOGON_SESSION
KrbGetMachineSession(VOID)
{
    PKRB_LOGON_SESSION Session;
    PCUNICODE_STRING Password;
    UNICODE_STRING Account;
    LUID SystemLuid = {KRB_SYSTEM_LUID, 0};
    WCHAR Buffer[64];
    NTSTATUS Status;

    RtlEnterCriticalSection(&KrbLock);
    Session = KrbMachineSession;
    if (Session != NULL)
        InterlockedIncrement(&Session->RefCount);
    RtlLeaveCriticalSection(&KrbLock);

    if (Session != NULL)
        return Session;

    if (KrbMachineRealm.Length == 0 && !NT_SUCCESS(KrbLoadMachineIdentity()))
        return NULL;

    Password = KrbGetMachinePassword(0);
    if (Password == NULL || KrbMachineName.Length / sizeof(WCHAR) >= ARRAYSIZE(Buffer) - 2)
        return NULL;

    RtlCopyMemory(Buffer, KrbMachineName.Buffer, KrbMachineName.Length);
    Buffer[KrbMachineName.Length / sizeof(WCHAR)] = L'$';
    Account.Buffer = Buffer;
    Account.Length = KrbMachineName.Length + sizeof(WCHAR);
    Account.MaximumLength = Account.Length;

    Status = KrbCreateSession(&SystemLuid,
                              &Account,
                              &KrbMachineRealm,
                              Password,
                              KRB_SESSION_MACHINE | KRB_SESSION_PRIVATE,
                              &Session);
    if (!NT_SUCCESS(Status))
        return NULL;

    Status = KrbBuildMachineSalt(&Session->Salt);
    if (!NT_SUCCESS(Status))
    {
        KrbReleaseSession(Session);
        return NULL;
    }

    RtlEnterCriticalSection(&KrbLock);
    if (KrbMachineSession == NULL)
    {
        KrbMachineSession = Session;
        InterlockedIncrement(&Session->RefCount);
    }
    else
    {
        /* Another thread won the race */
        KrbReleaseSession(Session);
        Session = KrbMachineSession;
        InterlockedIncrement(&Session->RefCount);
    }
    RtlLeaveCriticalSection(&KrbLock);

    return Session;
}


/* Derives, or reuses, the long term key of a session for one etype */
NTSTATUS
KrbSessionKeyForEType(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ LONG EType,
    _In_opt_ const KRB_DATA *Salt,
    _In_opt_ const KRB_DATA *Params,
    _Out_ PKRB_KEY Key)
{
    KRB_DATA SaltCopy = {0, NULL};
    UNICODE_STRING Password;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(Key, sizeof(*Key));

    RtlEnterCriticalSection(&KrbLock);

    /* A different salt from the KDC throws away what was derived */
    if (Salt != NULL &&
        (Session->Salt.Length != Salt->Length ||
         (Salt->Length != 0 && !RtlEqualMemory(Session->Salt.Data, Salt->Data, Salt->Length))))
    {
        PUCHAR Copy = KrbAlloc(Salt->Length);

        if (Copy == NULL)
        {
            RtlLeaveCriticalSection(&KrbLock);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        if (Salt->Length != 0)
            RtlCopyMemory(Copy, Salt->Data, Salt->Length);
        KrbFreeData(&Session->Salt);
        Session->Salt.Data = Copy;
        Session->Salt.Length = Salt->Length;
        Session->KeyCount = 0;
    }

    for (Index = 0; Index < Session->KeyCount; Index++)
    {
        if (Session->Keys[Index].EType == EType && Params == NULL)
        {
            *Key = Session->Keys[Index];
            RtlLeaveCriticalSection(&KrbLock);
            return STATUS_SUCCESS;
        }
    }

    if (!(Session->Flags & KRB_SESSION_PASSWORD))
    {
        RtlLeaveCriticalSection(&KrbLock);
        return SEC_E_NO_CREDENTIALS;
    }

    /* Derive outside the lock, PBKDF2 is slow */
    Status = KrbDupString(&Password, &Session->Password);
    if (NT_SUCCESS(Status) && Session->Salt.Length != 0)
    {
        SaltCopy.Data = KrbAlloc(Session->Salt.Length);
        if (SaltCopy.Data == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        else
        {
            RtlCopyMemory(SaltCopy.Data, Session->Salt.Data, Session->Salt.Length);
            SaltCopy.Length = Session->Salt.Length;
        }
    }
    RtlLeaveCriticalSection(&KrbLock);

    if (NT_SUCCESS(Status))
        Status = KrbStringToKey(EType, &Password, &SaltCopy, Params, Key);

    KrbFreeString(&Password);
    KrbFreeData(&SaltCopy);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Params == NULL)
    {
        RtlEnterCriticalSection(&KrbLock);
        if (Session->KeyCount < KRB_MAX_SESSION_KEYS)
            Session->Keys[Session->KeyCount++] = *Key;
        RtlLeaveCriticalSection(&KrbLock);
    }

    return STATUS_SUCCESS;
}


VOID
NTAPI
KrbLogonTerminated(
    _In_ PLUID LogonId)
{
    TRACE("KrbLogonTerminated(%lx:%lx)\n", LogonId->HighPart, LogonId->LowPart);
    KrbRemoveSession(LogonId);
}


/* TICKETS ******************************************************************/

PKRB_TICKET_ENTRY
KrbAllocTicket(VOID)
{
    PKRB_TICKET_ENTRY Ticket = KrbAlloc(sizeof(*Ticket));

    if (Ticket != NULL)
    {
        Ticket->RefCount = 1;
        InitializeListHead(&Ticket->Link);
    }

    return Ticket;
}


VOID
KrbReleaseTicket(
    _In_opt_ PKRB_TICKET_ENTRY Ticket)
{
    if (Ticket == NULL || InterlockedDecrement(&Ticket->RefCount) != 0)
        return;

    KrbFreeString(&Ticket->ClientName);
    KrbFreeString(&Ticket->ClientRealm);
    KrbFreeString(&Ticket->ServerName);
    KrbFreeString(&Ticket->ServerRealm);
    KrbFreeString(&Ticket->TargetName);
    KrbFreeString(&Ticket->TargetRealm);
    KrbFreeString(&Ticket->AltTargetRealm);
    if (Ticket->Ticket != NULL)
    {
        RtlSecureZeroMemory(Ticket->Ticket, Ticket->TicketLength);
        KrbFree(Ticket->Ticket);
    }
    RtlSecureZeroMemory(&Ticket->SessionKey, sizeof(Ticket->SessionKey));
    KrbFree(Ticket);
}


static
BOOLEAN
KrbTicketMatches(
    _In_ PKRB_TICKET_ENTRY Ticket,
    _In_opt_ PCUNICODE_STRING ServerName,
    _In_opt_ PCUNICODE_STRING Realm)
{
    if (ServerName != NULL && ServerName->Length != 0 &&
        !RtlEqualUnicodeString(&Ticket->ServerName, ServerName, TRUE) &&
        !RtlEqualUnicodeString(&Ticket->TargetName, ServerName, TRUE))
    {
        return FALSE;
    }

    if (Realm != NULL && Realm->Length != 0 &&
        !RtlEqualUnicodeString(&Ticket->ServerRealm, Realm, TRUE) &&
        !RtlEqualUnicodeString(&Ticket->TargetRealm, Realm, TRUE))
    {
        return FALSE;
    }

    return TRUE;
}


VOID
KrbCacheTicket(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PKRB_TICKET_ENTRY Ticket)
{
    PLIST_ENTRY Entry;
    ULONG Count = 0;

    RtlEnterCriticalSection(&KrbLock);

    /* One ticket per service, the newest one wins */
    for (Entry = Session->Tickets.Flink; Entry != &Session->Tickets;)
    {
        PKRB_TICKET_ENTRY Old = CONTAINING_RECORD(Entry, KRB_TICKET_ENTRY, Link);

        Entry = Entry->Flink;
        if ((Old->CacheFlags & KRB_CACHE_TGT) == (Ticket->CacheFlags & KRB_CACHE_TGT) &&
            RtlEqualUnicodeString(&Old->ServerName, &Ticket->ServerName, TRUE) &&
            RtlEqualUnicodeString(&Old->ServerRealm, &Ticket->ServerRealm, TRUE) &&
            RtlEqualUnicodeString(&Old->ClientName, &Ticket->ClientName, TRUE))
        {
            RemoveEntryList(&Old->Link);
            InitializeListHead(&Old->Link);
            KrbReleaseTicket(Old);
            continue;
        }
        Count++;
    }

    /* Over the limit the oldest service tickets go first */
    while (Count >= KrbParams.MaximumTickets && Count != 0)
    {
        PKRB_TICKET_ENTRY Oldest = NULL;

        for (Entry = Session->Tickets.Flink; Entry != &Session->Tickets; Entry = Entry->Flink)
        {
            PKRB_TICKET_ENTRY Candidate = CONTAINING_RECORD(Entry, KRB_TICKET_ENTRY, Link);

            if (!(Candidate->CacheFlags & KRB_CACHE_PRIMARY_TGT))
            {
                Oldest = Candidate;
                break;
            }
        }

        if (Oldest == NULL)
            break;

        RemoveEntryList(&Oldest->Link);
        InitializeListHead(&Oldest->Link);
        KrbReleaseTicket(Oldest);
        Count--;
    }

    InterlockedIncrement(&Ticket->RefCount);
    InsertTailList(&Session->Tickets, &Ticket->Link);
    RtlLeaveCriticalSection(&KrbLock);
}


PKRB_TICKET_ENTRY
KrbFindTicket(
    _In_ PKRB_LOGON_SESSION Session,
    _In_opt_ PCUNICODE_STRING ServerName,
    _In_opt_ PCUNICODE_STRING Realm,
    _In_ ULONG RequiredFlags)
{
    PLIST_ENTRY Entry;
    PKRB_TICKET_ENTRY Found = NULL;
    LARGE_INTEGER Now;

    NtQuerySystemTime(&Now);

    RtlEnterCriticalSection(&KrbLock);
    for (Entry = Session->Tickets.Flink; Entry != &Session->Tickets; Entry = Entry->Flink)
    {
        PKRB_TICKET_ENTRY Ticket = CONTAINING_RECORD(Entry, KRB_TICKET_ENTRY, Link);

        if ((Ticket->CacheFlags & RequiredFlags) != RequiredFlags)
            continue;

        /* Expired tickets stay listed until purged, but are not handed out */
        if (Ticket->EndTime.QuadPart <= Now.QuadPart)
            continue;

        if (!KrbTicketMatches(Ticket, ServerName, Realm))
            continue;

        InterlockedIncrement(&Ticket->RefCount);
        Found = Ticket;
        break;
    }
    RtlLeaveCriticalSection(&KrbLock);

    return Found;
}


ULONG
KrbPurgeTickets(
    _In_ PKRB_LOGON_SESSION Session,
    _In_opt_ PCUNICODE_STRING ServerName,
    _In_opt_ PCUNICODE_STRING Realm)
{
    PLIST_ENTRY Entry;
    ULONG Count = 0;

    RtlEnterCriticalSection(&KrbLock);
    for (Entry = Session->Tickets.Flink; Entry != &Session->Tickets;)
    {
        PKRB_TICKET_ENTRY Ticket = CONTAINING_RECORD(Entry, KRB_TICKET_ENTRY, Link);

        Entry = Entry->Flink;
        if (!KrbTicketMatches(Ticket, ServerName, Realm))
            continue;

        RemoveEntryList(&Ticket->Link);
        InitializeListHead(&Ticket->Link);
        KrbReleaseTicket(Ticket);
        Count++;
    }
    RtlLeaveCriticalSection(&KrbLock);

    return Count;
}


/* REPLAY CACHE *************************************************************/

/*
 * Remembers each authenticator for the skew window. Returns a Kerberos
 * error code: 0, KRB_AP_ERR_SKEW (37) or KRB_AP_ERR_REPEAT (34).
 */
NTSTATUS
KrbCheckReplay(
    _In_ const KRB_DATA *Authenticator,
    _In_ PLARGE_INTEGER CTime)
{
    PKRB_REPLAY_ENTRY Replay;
    PLIST_ENTRY Entry;
    LARGE_INTEGER Now;
    UCHAR Digest[16];
    NTSTATUS Status;

    NtQuerySystemTime(&Now);

    if (CTime->QuadPart > Now.QuadPart + KrbSkew.QuadPart ||
        CTime->QuadPart < Now.QuadPart - KrbSkew.QuadPart)
    {
        return KRB_AP_ERR_SKEW;
    }

    Status = KrbMd5(Authenticator->Data, Authenticator->Length, NULL, 0, Digest);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlEnterCriticalSection(&KrbLock);

    for (Entry = KrbReplays.Flink; Entry != &KrbReplays;)
    {
        Replay = CONTAINING_RECORD(Entry, KRB_REPLAY_ENTRY, Link);
        Entry = Entry->Flink;

        if (Replay->Expires.QuadPart < Now.QuadPart)
        {
            RemoveEntryList(&Replay->Link);
            KrbFree(Replay);
            KrbReplayCount--;
            continue;
        }

        if (RtlEqualMemory(Replay->Digest, Digest, sizeof(Digest)))
        {
            RtlLeaveCriticalSection(&KrbLock);
            return 34;
        }
    }

    if (KrbReplayCount < KRB_MAX_REPLAYS)
    {
        Replay = KrbAlloc(sizeof(*Replay));
        if (Replay != NULL)
        {
            RtlCopyMemory(Replay->Digest, Digest, sizeof(Digest));
            Replay->Expires.QuadPart = CTime->QuadPart + 2 * KrbSkew.QuadPart;
            InsertTailList(&KrbReplays, &Replay->Link);
            KrbReplayCount++;
        }
    }

    RtlLeaveCriticalSection(&KrbLock);
    return STATUS_SUCCESS;
}


/* KRB_CRED ******************************************************************/

/* Opens a KRB_CRED, trying Key then AltKey; an etype 0 part is plain text */
NTSTATUS
KrbTicketFromKrbCred(
    _In_ const KRB_DATA *Cred,
    _In_opt_ const KRB_KEY *Key,
    _In_opt_ const KRB_KEY *AltKey,
    _Out_ PKRB_TICKET_ENTRY *Result)
{
    KRB_TICKET Ticket;
    KRB_ENC_DATA EncPart;
    KRB_ENC_KDC_REP Info;
    KRB_DATA PRealm;
    KRB_NAME PName;
    KRB_DATA Plain = {0, NULL};
    KRB_DATA View;
    PKRB_TICKET_ENTRY Entry = NULL;
    NTSTATUS Status;

    *Result = NULL;
    RtlZeroMemory(&PName, sizeof(PName));
    RtlZeroMemory(&Info, sizeof(Info));

    Status = KrbDecodeKrbCred(Cred, &Ticket, &EncPart);
    if (!NT_SUCCESS(Status))
        return Status;

    if (EncPart.EType == KRB_ETYPE_NULL)
    {
        View = EncPart.Cipher;
    }
    else
    {
        Status = SEC_E_DECRYPT_FAILURE;
        if (Key != NULL)
            Status = KrbDecrypt(Key, KRB_USAGE_KRB_CRED, EncPart.Cipher.Data, EncPart.Cipher.Length, &Plain);
        if (!NT_SUCCESS(Status) && AltKey != NULL)
            Status = KrbDecrypt(AltKey, KRB_USAGE_KRB_CRED, EncPart.Cipher.Data, EncPart.Cipher.Length, &Plain);
        if (!NT_SUCCESS(Status))
            return Status;
        View = Plain;
    }

    Status = KrbDecodeEncCredPart(&View, &Info, &PRealm, &PName);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Entry = KrbAllocTicket();
    if (Entry == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Status = KrbNameToString(&PName, &Entry->ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbUtf8ToUnicode(&PRealm, &Entry->ClientRealm);
    if (NT_SUCCESS(Status))
        Status = KrbNameToString(&Info.SName, &Entry->ServerName);
    if (NT_SUCCESS(Status))
        Status = KrbUtf8ToUnicode(&Info.SRealm, &Entry->ServerRealm);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Entry->TargetName, &Entry->ServerName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Entry->TargetRealm, &Entry->ServerRealm);
    if (NT_SUCCESS(Status))
    {
        Entry->Ticket = KrbAlloc(Ticket.Raw.Length);
        if (Entry->Ticket == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    RtlCopyMemory(Entry->Ticket, Ticket.Raw.Data, Ticket.Raw.Length);
    Entry->TicketLength = Ticket.Raw.Length;
    Entry->TicketEType = Ticket.EncPart.EType;
    Entry->ClientNameType = PName.Type;
    Entry->ServerNameType = Info.SName.Type;
    Entry->TicketFlags = Info.Flags;
    Entry->AuthTime = Info.AuthTime;
    Entry->StartTime = Info.StartTime;
    Entry->EndTime = Info.EndTime;
    Entry->RenewUntil = Info.RenewTill;
    Entry->SessionKey = Info.Key;

    if (Entry->ServerName.Length >= 7 * sizeof(WCHAR) &&
        _wcsnicmp(Entry->ServerName.Buffer, L"krbtgt/", 7) == 0)
    {
        Entry->CacheFlags |= KRB_CACHE_TGT;
    }

    *Result = Entry;
    Entry = NULL;

Quit:
    KrbReleaseTicket(Entry);
    RtlSecureZeroMemory(&Info, sizeof(Info));
    KrbFreeData(&Plain);
    return Status;
}


/* Packs one cached ticket as a KRB_CRED; without a key the part stays plain */
NTSTATUS
KrbTicketToKrbCred(
    _In_ PKRB_TICKET_ENTRY Entry,
    _In_opt_ const KRB_KEY *Key,
    _Out_ PKRB_DATA Cred)
{
    KRB_CRED_INFO Info;
    KRB_NAME PName;
    KRB_NAME SName;
    KRB_DATA PRealm = {0, NULL};
    KRB_DATA SRealm = {0, NULL};
    KRB_DATA Plain = {0, NULL};
    KRB_DATA TicketBytes;
    KRB_ENC_DATA EncPart;
    NTSTATUS Status;

    RtlZeroMemory(Cred, sizeof(*Cred));
    RtlZeroMemory(&PName, sizeof(PName));
    RtlZeroMemory(&SName, sizeof(SName));
    RtlZeroMemory(&EncPart, sizeof(EncPart));

    Status = KrbSplitName(&Entry->ClientName, Entry->ClientNameType, &PName);
    if (NT_SUCCESS(Status))
        Status = KrbSplitName(&Entry->ServerName, Entry->ServerNameType, &SName);
    if (NT_SUCCESS(Status))
        Status = KrbUnicodeToUtf8(&Entry->ClientRealm, &PRealm);
    if (NT_SUCCESS(Status))
        Status = KrbUnicodeToUtf8(&Entry->ServerRealm, &SRealm);

    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Info, sizeof(Info));
        Info.Key = &Entry->SessionKey;
        Info.PRealm = &PRealm;
        Info.PName = &PName;
        Info.Flags = Entry->TicketFlags;
        Info.AuthTime = Entry->AuthTime;
        Info.StartTime = Entry->StartTime;
        Info.EndTime = Entry->EndTime;
        Info.RenewTill = Entry->RenewUntil;
        Info.SRealm = &SRealm;
        Info.SName = &SName;
        Status = KrbEncodeEncCredPart(&Info, &Plain);
    }

    if (NT_SUCCESS(Status))
    {
        if (Key != NULL)
        {
            EncPart.EType = Key->EType;
            Status = KrbEncrypt(Key, KRB_USAGE_KRB_CRED, Plain.Data, Plain.Length, &EncPart.Cipher);
        }
        else
        {
            EncPart.EType = KRB_ETYPE_NULL;
            EncPart.Cipher = Plain;
        }
    }

    if (NT_SUCCESS(Status))
    {
        TicketBytes.Data = Entry->Ticket;
        TicketBytes.Length = Entry->TicketLength;
        Status = KrbEncodeKrbCred(&TicketBytes, &EncPart, Cred);
    }

    if (Key != NULL)
        KrbFreeData(&EncPart.Cipher);
    if (Plain.Data != NULL)
        RtlSecureZeroMemory(Plain.Data, Plain.Length);
    KrbFreeData(&Plain);
    KrbFreeData(&PRealm);
    KrbFreeData(&SRealm);
    KrbFreeName(&PName);
    KrbFreeName(&SName);
    return Status;
}
