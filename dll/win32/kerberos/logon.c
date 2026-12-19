/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Interactive and S4U logons against a domain
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

/* Longest user name, domain or password accepted, in bytes */
#define KRB_MAX_LOGON_FIELD     0x200

/* Everything a successful logon hands back to lsasrv */
typedef struct _KRB_LOGON_RESULT
{
    KRB_PAC_INFO Pac;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo;
    LARGE_INTEGER EndTime;
} KRB_LOGON_RESULT, *PKRB_LOGON_RESULT;

/* HELPERS ******************************************************************/

static
NTSTATUS
KrbRelocateLogonString(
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
        String->MaximumLength = 0;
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


static
NTSTATUS
KrbLsaCopyString(
    _In_ PCUNICODE_STRING Source,
    _Out_ PUNICODE_STRING Target)
{
    RtlZeroMemory(Target, sizeof(*Target));

    Target->Buffer = KrbLsa->AllocateLsaHeap(Source->Length + sizeof(WCHAR));
    if (Target->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Source->Length != 0)
        RtlCopyMemory(Target->Buffer, Source->Buffer, Source->Length);
    Target->Buffer[Source->Length / sizeof(WCHAR)] = UNICODE_NULL;
    Target->Length = Source->Length;
    Target->MaximumLength = Source->Length + sizeof(WCHAR);
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbLsaNewString(
    _In_ PCUNICODE_STRING Source,
    _Out_ PUNICODE_STRING *Target)
{
    PUNICODE_STRING String;
    NTSTATUS Status;

    *Target = NULL;

    String = KrbLsa->AllocateLsaHeap(sizeof(*String));
    if (String == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbLsaCopyString(Source, String);
    if (!NT_SUCCESS(Status))
    {
        KrbLsa->FreeLsaHeap(String);
        return Status;
    }

    *Target = String;
    return STATUS_SUCCESS;
}


static
VOID
KrbLsaFreeString(
    _Inout_opt_ PUNICODE_STRING *String)
{
    if (*String == NULL)
        return;

    if ((*String)->Buffer != NULL)
        KrbLsa->FreeLsaHeap((*String)->Buffer);
    KrbLsa->FreeLsaHeap(*String);
    *String = NULL;
}


static
PSID
KrbLsaCopySid(
    _In_ PSID Sid)
{
    ULONG Length = RtlLengthSid(Sid);
    PSID Copy = KrbLsa->AllocateLsaHeap(Length);

    if (Copy != NULL)
        RtlCopySid(Length, Copy, Sid);
    return Copy;
}


static
BOOLEAN
KrbIsLocalDomain(
    _In_ PCUNICODE_STRING Domain)
{
    UNICODE_STRING Dot = RTL_CONSTANT_STRING(L".");

    if (Domain->Length == 0)
        return FALSE;

    return RtlEqualUnicodeString(Domain, &KrbMachineName, TRUE) ||
           RtlEqualUnicodeString(Domain, &Dot, FALSE);
}


/* Account errors become a logon failure with the detail in SubStatus */
static
NTSTATUS
KrbLogonStatus(
    _In_ NTSTATUS Status,
    _Out_ PNTSTATUS SubStatus)
{
    switch (Status)
    {
        case STATUS_NO_SUCH_USER:
        case STATUS_WRONG_PASSWORD:
            *SubStatus = Status;
            return STATUS_LOGON_FAILURE;

        case STATUS_ACCOUNT_DISABLED:
        case STATUS_ACCOUNT_EXPIRED:
        case STATUS_INVALID_LOGON_HOURS:
        case STATUS_INVALID_WORKSTATION:
            *SubStatus = Status;
            return STATUS_ACCOUNT_RESTRICTION;

        default:
            *SubStatus = STATUS_SUCCESS;
            return Status;
    }
}


/* Ticket to our own account, opened with the machine keys, then the PAC */
static
NTSTATUS
KrbLogonFromTicket(
    _In_ PKRB_TICKET_ENTRY Ticket,
    _Out_opt_ PKRB_LOGON_SESSION *NetSession,
    _In_opt_ PKRB_LOGON_SESSION ServiceSession,
    _In_opt_ PLUID NetLogonId,
    _Out_ PKRB_LOGON_RESULT Result)
{
    KRB_CREDENTIAL Machine;
    KRB_TICKET Decoded;
    KRB_ENC_TICKET Part;
    KRB_DATA Raw;
    KRB_DATA Plain = {0, NULL};
    KRB_KEY ServerKey;
    LONG KrbError = 0;
    NTSTATUS Status;

    RtlZeroMemory(Result, sizeof(*Result));
    RtlZeroMemory(&Machine, sizeof(Machine));
    RtlZeroMemory(&Part, sizeof(Part));
    if (NetSession != NULL)
        *NetSession = NULL;

    Machine.Use = SECPKG_CRED_INBOUND;
    Machine.Session = KrbGetMachineSession();
    if (Machine.Session == NULL)
        return STATUS_NO_TRUST_LSA_SECRET;

    Raw.Data = Ticket->Ticket;
    Raw.Length = Ticket->TicketLength;
    Status = KrbDecodeTicket(&Raw, &Decoded);
    if (NT_SUCCESS(Status))
        Status = KrbDecryptTicket(&Machine, &Decoded, &Part, &Plain, &ServerKey, &KrbError);
    if (!NT_SUCCESS(Status))
    {
        WARN("Cannot open the logon ticket (0x%08lx, KRB error %ld)\n", Status, KrbError);
        goto Quit;
    }

    Status = KrbPacFromTicket(&Part, &ServerKey, &Result->Pac);
    if (NT_SUCCESS(Status))
        Status = KrbBuildTokenInfo(&Result->Pac, &Part.EndTime, &Result->TokenInfo);

    /* An S4U logon keeps its ticket so the service can go on as the client */
    if (NT_SUCCESS(Status) && NetSession != NULL)
    {
        Status = KrbCreateNetworkSession(NetLogonId,
                                         &Result->Pac,
                                         &Part.CRealm,
                                         &Part,
                                         &Decoded,
                                         ServiceSession,
                                         NetSession);
    }

    Result->EndTime = Part.EndTime;

Quit:
    if (!NT_SUCCESS(Status))
    {
        KrbFreeTokenInfo(Result->TokenInfo);
        KrbFreePacInfo(&Result->Pac);
        RtlZeroMemory(Result, sizeof(*Result));
    }
    RtlSecureZeroMemory(&ServerKey, sizeof(ServerKey));
    RtlSecureZeroMemory(&Part.Key, sizeof(Part.Key));
    KrbFreeData(&Plain);
    KrbReleaseSession(Machine.Session);
    return Status;
}


static
NTSTATUS
KrbBuildProfile(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ PKRB_PAC_INFO Pac,
    _Out_ PVOID *ProfileBuffer,
    _Out_ PULONG ProfileBufferSize)
{
    PCUNICODE_STRING Sources[6];
    PUNICODE_STRING Targets[6];
    PKERB_INTERACTIVE_PROFILE Local;
    PUCHAR ClientBase = NULL;
    PUCHAR Cursor;
    ULONG Size;
    ULONG Index;
    NTSTATUS Status;

    Sources[0] = &Pac->LogonScript;
    Sources[1] = &Pac->HomeDirectory;
    Sources[2] = &Pac->FullName;
    Sources[3] = &Pac->ProfilePath;
    Sources[4] = &Pac->HomeDirectoryDrive;
    Sources[5] = &Pac->LogonServer;

    Size = sizeof(*Local);
    for (Index = 0; Index < ARRAYSIZE(Sources); Index++)
        Size += Sources[Index]->Length + sizeof(WCHAR);

    Local = KrbAlloc(Size);
    if (Local == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbLsa->AllocateClientBuffer(ClientRequest, Size, (PVOID *)&ClientBase);
    if (!NT_SUCCESS(Status))
    {
        KrbFree(Local);
        return Status;
    }

    Local->MessageType = KerbInteractiveProfile;
    Local->LogonCount = Pac->LogonCount;
    Local->BadPasswordCount = Pac->BadPasswordCount;
    Local->LogonTime = Pac->LogonTime;
    Local->LogoffTime = Pac->LogoffTime;
    Local->KickOffTime = Pac->KickOffTime;
    Local->PasswordLastSet = Pac->PasswordLastSet;
    Local->PasswordCanChange = Pac->PasswordCanChange;
    Local->PasswordMustChange = Pac->PasswordMustChange;
    Local->UserFlags = Pac->UserFlags;

    Targets[0] = &Local->LogonScript;
    Targets[1] = &Local->HomeDirectory;
    Targets[2] = &Local->FullName;
    Targets[3] = &Local->ProfilePath;
    Targets[4] = &Local->HomeDirectoryDrive;
    Targets[5] = &Local->LogonServer;

    Cursor = (PUCHAR)(Local + 1);
    for (Index = 0; Index < ARRAYSIZE(Sources); Index++)
    {
        if (Sources[Index]->Length != 0)
            RtlCopyMemory(Cursor, Sources[Index]->Buffer, Sources[Index]->Length);
        Targets[Index]->Length = Sources[Index]->Length;
        Targets[Index]->MaximumLength = Sources[Index]->Length + sizeof(WCHAR);
        Targets[Index]->Buffer = (PWSTR)(ClientBase + (Cursor - (PUCHAR)Local));
        Cursor += Targets[Index]->MaximumLength;
    }

    Status = KrbLsa->CopyToClientBuffer(ClientRequest, Size, ClientBase, Local);
    KrbFree(Local);
    if (!NT_SUCCESS(Status))
    {
        KrbLsa->FreeClientBuffer(ClientRequest, ClientBase);
        return Status;
    }

    *ProfileBuffer = ClientBase;
    *ProfileBufferSize = Size;
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbFillPrimaryCred(
    _In_ PLUID LogonId,
    _In_ PKRB_PAC_INFO Pac,
    _In_opt_ PCUNICODE_STRING Password,
    _Out_ PSECPKG_PRIMARY_CRED Primary)
{
    NTSTATUS Status;

    RtlZeroMemory(Primary, sizeof(*Primary));
    Primary->LogonId = *LogonId;

    Status = KrbLsaCopyString(&Pac->EffectiveName, &Primary->DownlevelName);
    if (NT_SUCCESS(Status))
        Status = KrbLsaCopyString(&Pac->LogonDomainName, &Primary->DomainName);
    if (NT_SUCCESS(Status))
        Status = KrbLsaCopyString(&Pac->DnsDomainName, &Primary->DnsDomainName);
    if (NT_SUCCESS(Status))
        Status = KrbLsaCopyString(&Pac->Upn, &Primary->Upn);
    if (NT_SUCCESS(Status))
        Status = KrbLsaCopyString(&Pac->LogonServer, &Primary->LogonServer);
    if (NT_SUCCESS(Status) && Password != NULL)
    {
        Status = KrbLsaCopyString(Password, &Primary->Password);
        Primary->Flags |= PRIMARY_CRED_CLEAR_PASSWORD;
    }
    if (NT_SUCCESS(Status) && Pac->UserSid != NULL)
    {
        Primary->UserSid = KrbLsaCopySid(Pac->UserSid);
        if (Primary->UserSid == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    /* lsasrv frees whatever was set, even on failure */
    return Status;
}


static
VOID
KrbFreeLogonResult(
    _Inout_ PKRB_LOGON_RESULT Result)
{
    KrbFreeTokenInfo(Result->TokenInfo);
    KrbFreePacInfo(&Result->Pac);
    RtlZeroMemory(Result, sizeof(*Result));
}


/* LOGON KINDS **************************************************************/

static
NTSTATUS
KrbInteractiveLogon(
    _In_ PKERB_INTERACTIVE_LOGON Logon,
    _In_opt_ PLUID UnlockLogonId,
    _In_ PLUID LogonId,
    _Out_ PKRB_LOGON_RESULT Result)
{
    PKRB_LOGON_SESSION Session = NULL;
    PKRB_TICKET_ENTRY Tgt = NULL;
    PKRB_TICKET_ENTRY Ticket = NULL;
    UNICODE_STRING Realm = {0};
    UNICODE_STRING Target = {0};
    UNICODE_STRING Name = Logon->UserName;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(Result, sizeof(*Result));

    /* user@suffix with no domain goes out as an enterprise name */
    for (Index = 0; Index < Name.Length / sizeof(WCHAR); Index++)
    {
        if (Name.Buffer[Index] == L'@')
            break;
    }

    if (Logon->LogonDomainName.Length == 0 && Index < Name.Length / sizeof(WCHAR))
        Status = KrbDupString(&Realm, &KrbMachineRealm);
    else if (Logon->LogonDomainName.Length == 0 ||
             RtlEqualUnicodeString(&Logon->LogonDomainName, &KrbNetbiosDomain, TRUE))
        Status = KrbDupString(&Realm, &KrbMachineRealm);
    else
        Status = KrbDupString(&Realm, &Logon->LogonDomainName);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Realm.Length == 0 && Index == Name.Length / sizeof(WCHAR))
    {
        KrbFreeString(&Realm);
        return STATUS_NO_LOGON_SERVERS;
    }

    Status = KrbCreateSession(LogonId, &Name, &Realm, &Logon->Password, 0, &Session);
    KrbFreeString(&Realm);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbGetTgt(Session, &Tgt);
    if (!NT_SUCCESS(Status))
    {
        WARN("No TGT for %wZ (0x%08lx)\n", &Name, Status);
        goto Quit;
    }

    /* The token comes from a ticket to this machine */
    Target.MaximumLength = KrbMachineName.Length + 2 * sizeof(WCHAR);
    Target.Buffer = KrbAlloc(Target.MaximumLength);
    if (Target.Buffer == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }
    RtlAppendUnicodeStringToString(&Target, &KrbMachineName);
    RtlAppendUnicodeToString(&Target, L"$");

    Status = KrbGetServiceTicket(Session, &Target, KrbParams.RequestOptions | KRB_KDC_FORWARDABLE, &Ticket);
    if (NT_SUCCESS(Status))
        Status = KrbLogonFromTicket(Ticket, NULL, NULL, NULL, Result);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* An unlock refreshes the tickets of the session being unlocked */
    if (UnlockLogonId != NULL)
    {
        PKRB_LOGON_SESSION Old = KrbReferenceSession(UnlockLogonId);

        if (Old != NULL)
        {
            PKRB_LOGON_SESSION Fresh;

            if (NT_SUCCESS(KrbCreateSession(UnlockLogonId, &Name, &Session->Realm, &Logon->Password, 0, &Fresh)))
            {
                KrbCacheTicket(Fresh, Tgt);
                KrbReleaseSession(Fresh);
            }
            KrbReleaseSession(Old);
        }
    }

Quit:
    if (!NT_SUCCESS(Status))
        KrbRemoveSession(LogonId);
    KrbFree(Target.Buffer);
    KrbReleaseTicket(Ticket);
    KrbReleaseTicket(Tgt);
    KrbReleaseSession(Session);
    return Status;
}


static
NTSTATUS
KrbS4ULogon(
    _In_ PKERB_S4U_LOGON Logon,
    _In_ PLUID LogonId,
    _Out_ PKRB_LOGON_RESULT Result)
{
    PKRB_LOGON_SESSION Service;
    PKRB_LOGON_SESSION NetSession = NULL;
    PKRB_TICKET_ENTRY Ticket = NULL;
    NTSTATUS Status;

    RtlZeroMemory(Result, sizeof(*Result));

    Service = KrbGetMachineSession();
    if (Service == NULL)
        return STATUS_NO_LOGON_SERVERS;

    Status = KrbS4USelf(Service, &Logon->ClientUpn, &Logon->ClientRealm, &Ticket);
    if (NT_SUCCESS(Status))
        Status = KrbLogonFromTicket(Ticket, &NetSession, Service, LogonId, Result);

    if (NetSession != NULL)
        KrbReleaseSession(NetSession);
    KrbReleaseTicket(Ticket);
    KrbReleaseSession(Service);
    return Status;
}


/* ENTRY POINT **************************************************************/

NTSTATUS
NTAPI
KrbLogonUserEx2(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_reads_bytes_(SubmitBufferSize) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize,
    _Outptr_result_bytebuffer_(*ProfileBufferSize) PVOID *ProfileBuffer,
    _Out_ PULONG ProfileBufferSize,
    _Out_ PLUID LogonId,
    _Out_ PNTSTATUS SubStatus,
    _Out_ PLSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Outptr_ PVOID *TokenInformation,
    _Out_ PUNICODE_STRING *AccountName,
    _Out_ PUNICODE_STRING *AuthenticatingAuthority,
    _Out_ PUNICODE_STRING *MachineName,
    _Out_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _Outptr_ PSECPKG_SUPPLEMENTAL_CRED_ARRAY *SupplementalCredentials)
{
    PKERB_INTERACTIVE_LOGON Submit = ProtocolSubmitBuffer;
    PKERB_S4U_LOGON S4U = ProtocolSubmitBuffer;
    UNICODE_STRING Empty = {0, 0, NULL};
    KRB_LOGON_RESULT Result;
    PLUID UnlockLogonId = NULL;
    BOOLEAN SessionMade = FALSE;
    BOOLEAN KeepPassword = FALSE;
    ULONG MessageType;
    NTSTATUS Status;

    TRACE("KrbLogonUserEx2(%d %lu)\n", LogonType, SubmitBufferSize);

    *ProfileBuffer = NULL;
    *ProfileBufferSize = 0;
    *SubStatus = STATUS_SUCCESS;
    *TokenInformation = NULL;
    *AccountName = NULL;
    *AuthenticatingAuthority = NULL;
    *MachineName = NULL;
    *SupplementalCredentials = NULL;
    RtlZeroMemory(LogonId, sizeof(*LogonId));
    RtlZeroMemory(&Result, sizeof(Result));

    if (!KrbInLsa)
        return STATUS_INVALID_SERVER_STATE;

    switch (LogonType)
    {
        case Interactive:
        case Network:
        case Batch:
        case Service:
        case NetworkCleartext:
        case RemoteInteractive:
        case CachedInteractive:
            break;
        default:
            return STATUS_INVALID_LOGON_TYPE;
    }

    if (SubmitBufferSize < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    MessageType = *(PULONG)ProtocolSubmitBuffer;
    switch (MessageType)
    {
        case KerbInteractiveLogon:
        case KerbWorkstationUnlockLogon:
            /* Cached logons belong to MSV1_0 */
            if (LogonType == CachedInteractive)
                return STATUS_INVALID_LOGON_TYPE;

            if (SubmitBufferSize < (MessageType == KerbInteractiveLogon ? sizeof(KERB_INTERACTIVE_LOGON)
                                                                         : sizeof(KERB_INTERACTIVE_UNLOCK_LOGON)))
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (MessageType == KerbWorkstationUnlockLogon)
                UnlockLogonId = &((PKERB_INTERACTIVE_UNLOCK_LOGON)ProtocolSubmitBuffer)->LogonId;

            if (Submit->UserName.Buffer == NULL)
                return STATUS_INVALID_PARAMETER;

            Status = KrbRelocateLogonString(&Submit->UserName, ProtocolSubmitBuffer, ClientBufferBase,
                                            SubmitBufferSize, sizeof(*Submit));
            if (NT_SUCCESS(Status))
                Status = KrbRelocateLogonString(&Submit->LogonDomainName, ProtocolSubmitBuffer,
                                                ClientBufferBase, SubmitBufferSize, sizeof(*Submit));
            if (NT_SUCCESS(Status))
                Status = KrbRelocateLogonString(&Submit->Password, ProtocolSubmitBuffer, ClientBufferBase,
                                                SubmitBufferSize, sizeof(*Submit));
            if (!NT_SUCCESS(Status))
                return Status;

            if (Submit->UserName.Length > KRB_MAX_LOGON_FIELD ||
                Submit->Password.Length > KRB_MAX_LOGON_FIELD)
            {
                return STATUS_NAME_TOO_LONG;
            }

            /* Local accounts are for MSV1_0 */
            if (KrbIsLocalDomain(&Submit->LogonDomainName))
                return STATUS_NO_LOGON_SERVERS;
            break;

        case KerbS4ULogon:
            if (LogonType == CachedInteractive)
                return STATUS_INVALID_LOGON_TYPE;
            if (SubmitBufferSize < sizeof(KERB_S4U_LOGON))
                return STATUS_INVALID_PARAMETER;
            if (LogonType != Network && LogonType != Batch)
                return STATUS_INVALID_LOGON_TYPE;

            Status = KrbRelocateLogonString(&S4U->ClientUpn, ProtocolSubmitBuffer, ClientBufferBase,
                                            SubmitBufferSize, sizeof(*S4U));
            if (NT_SUCCESS(Status))
                Status = KrbRelocateLogonString(&S4U->ClientRealm, ProtocolSubmitBuffer, ClientBufferBase,
                                                SubmitBufferSize, sizeof(*S4U));
            if (!NT_SUCCESS(Status))
                return Status;
            break;

        case KerbTicketLogon:
        case KerbTicketUnlockLogon:
        case KerbSmartCardLogon:
        case KerbSmartCardUnlockLogon:
        case KerbCertificateLogon:
        case KerbCertificateS4ULogon:
        case KerbCertificateUnlockLogon:
            return STATUS_NOT_SUPPORTED;

        default:
            return STATUS_INVALID_INFO_CLASS;
    }

    Status = NtAllocateLocallyUniqueId(LogonId);
    if (NT_SUCCESS(Status))
        Status = KrbLsa->CreateLogonSession(LogonId);
    if (!NT_SUCCESS(Status))
        return Status;
    SessionMade = TRUE;

    if (MessageType == KerbS4ULogon)
    {
        Status = KrbS4ULogon(S4U, LogonId, &Result);
    }
    else
    {
        Status = KrbInteractiveLogon(Submit, UnlockLogonId, LogonId, &Result);
        KeepPassword = TRUE;
    }

    if (!NT_SUCCESS(Status))
    {
        Status = KrbLogonStatus(Status, SubStatus);
        goto Quit;
    }

    Status = KrbBuildProfile(ClientRequest, &Result.Pac, ProfileBuffer, ProfileBufferSize);
    if (NT_SUCCESS(Status))
        Status = KrbLsaNewString(&Result.Pac.EffectiveName, AccountName);
    if (NT_SUCCESS(Status))
        Status = KrbLsaNewString(&Result.Pac.LogonDomainName, AuthenticatingAuthority);
    if (NT_SUCCESS(Status))
        Status = KrbLsaNewString(&Empty, MachineName);
    if (NT_SUCCESS(Status))
        Status = KrbFillPrimaryCred(LogonId,
                                    &Result.Pac,
                                    KeepPassword ? &Submit->Password : NULL,
                                    PrimaryCredentials);
    if (!NT_SUCCESS(Status))
        goto Quit;

    *TokenInformationType = LsaTokenInformationV1;
    *TokenInformation = Result.TokenInfo;
    Result.TokenInfo = NULL;
    SessionMade = FALSE;

Quit:
    if (SessionMade)
    {
        KrbRemoveSession(LogonId);
        KrbLsa->DeleteLogonSession(LogonId);

        if (*ProfileBuffer != NULL)
        {
            KrbLsa->FreeClientBuffer(ClientRequest, *ProfileBuffer);
            *ProfileBuffer = NULL;
            *ProfileBufferSize = 0;
        }
        KrbLsaFreeString(AccountName);
        KrbLsaFreeString(AuthenticatingAuthority);
        KrbLsaFreeString(MachineName);
    }

    KrbFreeLogonResult(&Result);
    TRACE("KrbLogonUserEx2 done 0x%08lx/0x%08lx\n", Status, *SubStatus);
    return Status;
}
