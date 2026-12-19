/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service side ticket handling and network logon tokens
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

/* lsasrv export, applies remote UAC filtering to network tokens */
NTSTATUS
NTAPI
LsaISetSupplementalTokenInfo(
    _Inout_ PHANDLE Token,
    _In_opt_ PVOID Information,
    _Out_ PULONG Flags);

#define KRB_AP_ERR_TKT_EXPIRED      32
#define KRB_AP_ERR_TKT_NYV          33
#define KRB_AP_ERR_MODIFIED         41
#define KRB_AP_ERR_USER_TO_USER     69

#define KRB_TKT_INVALID             0x01000000

static const CHAR KrbTokenSourceName[TOKEN_SOURCE_LENGTH] = {'K', 'e', 'r', 'b', 'e', 'r', 'o', 's'};


/* Old machine password, salted like the current one */
static
NTSTATUS
KrbOldMachineKey(
    _In_ LONG EType,
    _Out_ PKRB_KEY Key)
{
    PCUNICODE_STRING Password = KrbGetMachinePassword(1);
    KRB_DATA Salt;
    NTSTATUS Status;

    if (Password == NULL)
        return SEC_E_NO_CREDENTIALS;

    Status = KrbBuildMachineSalt(&Salt);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbStringToKey(EType, Password, &Salt, NULL, Key);
    KrbFreeData(&Salt);
    return Status;
}


/*
 * Candidate keys for a ticket, current password first. Attempt counts up
 * until SEC_E_NO_CREDENTIALS says there is nothing left to try.
 */
NTSTATUS
KrbGetServerKey(
    _In_ PKRB_CREDENTIAL Credential,
    _In_ LONG EType,
    _In_ ULONG Kvno,
    _In_ ULONG Attempt,
    _Out_ PKRB_KEY Key)
{
    PKRB_LOGON_SESSION Session = Credential->Session;
    KRB_DATA Salt = {0, NULL};
    UNICODE_STRING Realm;
    KRB_NAME Name;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Kvno);

    RtlZeroMemory(Key, sizeof(*Key));

    if (Session == NULL || !(Session->Flags & KRB_SESSION_PASSWORD))
        return SEC_E_NO_CREDENTIALS;

    if (Attempt == 1 && (Session->Flags & KRB_SESSION_MACHINE))
        return KrbOldMachineKey(EType, Key);
    if (Attempt != 0)
        return SEC_E_NO_CREDENTIALS;

    /* A service account that never went through AS uses the default salt */
    if (Session->Salt.Length == 0 && EType != KERB_ETYPE_RC4_HMAC_NT)
    {
        Status = KrbParsePrincipal(&Session->UserName, KRB_NT_PRINCIPAL, &Name, &Realm);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = KrbBuildDefaultSalt(Realm.Length ? &Realm : &Session->Realm, &Name, &Salt);
        KrbFreeName(&Name);
        KrbFreeString(&Realm);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = KrbSessionKeyForEType(Session, EType, Salt.Length ? &Salt : NULL, NULL, Key);
    KrbFreeData(&Salt);
    return Status;
}


NTSTATUS
KrbDecryptTicket(
    _In_ PKRB_CREDENTIAL Credential,
    _In_ const KRB_TICKET *Ticket,
    _Out_ PKRB_ENC_TICKET Part,
    _Out_ PKRB_DATA Plain,
    _Out_ PKRB_KEY ServerKey,
    _Out_ PLONG KrbError)
{
    LARGE_INTEGER Now;
    ULONG Attempt;
    NTSTATUS Status = SEC_E_NO_CREDENTIALS;

    RtlZeroMemory(Part, sizeof(*Part));
    RtlZeroMemory(Plain, sizeof(*Plain));
    RtlZeroMemory(ServerKey, sizeof(*ServerKey));
    *KrbError = 0;

    if (!KrbIsKnownEType(Ticket->EncPart.EType))
    {
        *KrbError = KRB_AP_ERR_MODIFIED;
        return SEC_E_ETYPE_NOT_SUPP;
    }

    for (Attempt = 0; ; Attempt++)
    {
        KRB_KEY Key;
        NTSTATUS KeyStatus;

        KeyStatus = KrbGetServerKey(Credential, Ticket->EncPart.EType, Ticket->EncPart.Kvno, Attempt, &Key);
        if (!NT_SUCCESS(KeyStatus))
        {
            if (Attempt == 0)
            {
                *KrbError = KRB_AP_ERR_USER_TO_USER;
                return SEC_E_NO_CREDENTIALS;
            }
            break;
        }

        Status = KrbDecrypt(&Key,
                            KRB_USAGE_TICKET,
                            Ticket->EncPart.Cipher.Data,
                            Ticket->EncPart.Cipher.Length,
                            Plain);
        if (NT_SUCCESS(Status))
        {
            *ServerKey = Key;
            RtlSecureZeroMemory(&Key, sizeof(Key));
            break;
        }

        RtlSecureZeroMemory(&Key, sizeof(Key));
        if (Status != STATUS_WRONG_PASSWORD)
            break;
    }

    if (!NT_SUCCESS(Status))
    {
        WARN("No key for the ticket of %wZ decrypts it (0x%08lx)\n", &Credential->Session->UserName, Status);
        *KrbError = KRB_AP_ERR_MODIFIED;
        return KrbMapKdcError(KRB_AP_ERR_MODIFIED);
    }

    Status = KrbDecodeEncTicket(Plain, Part);
    if (!NT_SUCCESS(Status))
    {
        KrbFreeData(Plain);
        RtlSecureZeroMemory(ServerKey, sizeof(*ServerKey));
        *KrbError = KRB_AP_ERR_MODIFIED;
        return SEC_E_INVALID_TOKEN;
    }

    /* Start time gets twice the skew, like the Windows check */
    KrbGetTime(&Now, NULL);
    if (Part->EndTime.QuadPart < Now.QuadPart - KrbSkew.QuadPart)
        *KrbError = KRB_AP_ERR_TKT_EXPIRED;
    else if (Part->StartTime.QuadPart > Now.QuadPart + 2 * KrbSkew.QuadPart &&
             !(Part->Flags & KRB_TKT_INVALID))
        *KrbError = KRB_AP_ERR_TKT_NYV;

    if (*KrbError != 0)
    {
        KrbFreeData(Plain);
        RtlSecureZeroMemory(ServerKey, sizeof(*ServerKey));
        RtlZeroMemory(Part, sizeof(*Part));
        return KrbMapKdcError(*KrbError);
    }

    return STATUS_SUCCESS;
}


/* Finds, checks and parses the PAC of a decrypted ticket */
NTSTATUS
KrbPacFromTicket(
    _In_ PKRB_ENC_TICKET Part,
    _In_ const KRB_KEY *ServerKey,
    _Out_ PKRB_PAC_INFO Info)
{
    UNICODE_STRING ClientName = {0};
    KRB_DATA Pac;
    NTSTATUS Status;

    RtlZeroMemory(Info, sizeof(*Info));

    /* Without a PAC there is no authorization data to build a token from */
    Status = KrbFindPac(&Part->AuthData, &Pac);
    if (!NT_SUCCESS(Status))
    {
        WARN("Ticket carries no PAC\n");
        return Status;
    }

    Status = KrbNameToString(&Part->CName, &ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbVerifyPac(&Pac, ServerKey, &Part->AuthTime, &ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbParsePac(&Pac, Info);
    KrbFreeString(&ClientName);
    return Status;
}


NTSTATUS
KrbTokenFromTicket(
    _In_ PKRB_ENC_TICKET Part,
    _In_ const KRB_KEY *ServerKey,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _Out_ PLUID LogonId,
    _Out_ PHANDLE Token,
    _Out_opt_ PKRB_PAC_INFO PacInfo)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo = NULL;
    SECPKG_PRIMARY_CRED PrimaryCred;
    TOKEN_SOURCE Source;
    KRB_PAC_INFO Info;
    BOOLEAN SessionMade = FALSE;
    NTSTATUS SubStatus;
    ULONG Flags;
    NTSTATUS Status;

    RtlZeroMemory(LogonId, sizeof(*LogonId));
    RtlZeroMemory(&Info, sizeof(Info));
    *Token = NULL;
    if (PacInfo != NULL)
        RtlZeroMemory(PacInfo, sizeof(*PacInfo));

    Status = KrbPacFromTicket(Part, ServerKey, &Info);
    if (!NT_SUCCESS(Status))
    {
        KrbFreePacInfo(&Info);
        return Status;
    }

    Status = KrbBuildTokenInfo(&Info, &Part->EndTime, &TokenInfo);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = NtAllocateLocallyUniqueId(LogonId);
    if (NT_SUCCESS(Status))
        Status = KrbLsa->CreateLogonSession(LogonId);
    if (!NT_SUCCESS(Status))
        goto Quit;
    SessionMade = TRUE;

    RtlZeroMemory(&PrimaryCred, sizeof(PrimaryCred));
    PrimaryCred.LogonId = *LogonId;
    PrimaryCred.DownlevelName = Info.EffectiveName;
    PrimaryCred.DomainName = Info.LogonDomainName;
    PrimaryCred.Upn = Info.Upn;
    PrimaryCred.DnsDomainName = Info.DnsDomainName;
    PrimaryCred.UserSid = Info.UserSid;
    PrimaryCred.LogonServer = Info.LogonServer;

    RtlCopyMemory(Source.SourceName, KrbTokenSourceName, sizeof(Source.SourceName));
    NtAllocateLocallyUniqueId(&Source.SourceIdentifier);

    /* CreateTokenEx owns the token information from here on */
    Status = KrbLsa->CreateTokenEx(LogonId,
                                   &Source,
                                   LogonType,
                                   Level,
                                   LsaTokenInformationV1,
                                   TokenInfo,
                                   NULL,
                                   NULL,
                                   &Info.ProfilePath,
                                   &PrimaryCred,
                                   SecSessionPrimaryCred,
                                   Token,
                                   &SubStatus);
    TokenInfo = NULL;
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateTokenEx failed 0x%08lx/0x%08lx\n", Status, SubStatus);
        goto Quit;
    }

    if (LogonType == Network)
    {
        Status = LsaISetSupplementalTokenInfo(Token, NULL, &Flags);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsaISetSupplementalTokenInfo failed 0x%08lx\n", Status);
            NtClose(*Token);
            *Token = NULL;
            goto Quit;
        }
    }

    SessionMade = FALSE;
    if (PacInfo != NULL)
    {
        *PacInfo = Info;
        RtlZeroMemory(&Info, sizeof(Info));
    }

Quit:
    if (SessionMade)
    {
        KrbLsa->DeleteLogonSession(LogonId);
        RtlZeroMemory(LogonId, sizeof(*LogonId));
    }
    KrbFreeTokenInfo(TokenInfo);
    KrbFreePacInfo(&Info);
    return Status;
}


/*
 * Kerberos side of a network logon. The client's service ticket stays as
 * evidence so the service can ask for S4U2Proxy tickets as the client.
 */
NTSTATUS
KrbCreateNetworkSession(
    _In_ PLUID LogonId,
    _In_ PKRB_PAC_INFO PacInfo,
    _In_ const KRB_DATA *ClientRealm,
    _In_ const KRB_ENC_TICKET *Part,
    _In_ const KRB_TICKET *Ticket,
    _In_opt_ PKRB_LOGON_SESSION ServiceSession,
    _Out_ PKRB_LOGON_SESSION *Session)
{
    PKRB_TICKET_ENTRY Evidence;
    PKRB_LOGON_SESSION New;
    UNICODE_STRING Realm;
    NTSTATUS Status;

    *Session = NULL;

    Status = KrbUtf8ToUnicode(ClientRealm, &Realm);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbCreateSession(LogonId, &PacInfo->EffectiveName, &Realm, NULL, KRB_SESSION_NO_TGT, &New);
    KrbFreeString(&Realm);
    if (!NT_SUCCESS(Status))
        return Status;

    Evidence = KrbAllocTicket();
    if (Evidence == NULL)
    {
        KrbReleaseSession(New);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = KrbNameToString(&Part->CName, &Evidence->ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbUtf8ToUnicode(&Part->CRealm, &Evidence->ClientRealm);
    if (NT_SUCCESS(Status))
        Status = KrbNameToString(&Ticket->Name, &Evidence->ServerName);
    if (NT_SUCCESS(Status))
        Status = KrbUtf8ToUnicode(&Ticket->Realm, &Evidence->ServerRealm);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Evidence->TargetName, &Evidence->ServerName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Evidence->TargetRealm, &Evidence->ServerRealm);
    if (NT_SUCCESS(Status))
    {
        Evidence->Ticket = KrbAlloc(Ticket->Raw.Length);
        if (Evidence->Ticket == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!NT_SUCCESS(Status))
    {
        KrbReleaseTicket(Evidence);
        KrbReleaseSession(New);
        return Status;
    }

    RtlCopyMemory(Evidence->Ticket, Ticket->Raw.Data, Ticket->Raw.Length);
    Evidence->TicketLength = Ticket->Raw.Length;
    Evidence->TicketEType = Ticket->EncPart.EType;
    Evidence->ClientNameType = Part->CName.Type;
    Evidence->ServerNameType = Ticket->Name.Type;
    Evidence->TicketFlags = Part->Flags;
    Evidence->AuthTime = Part->AuthTime;
    Evidence->StartTime = Part->StartTime;
    Evidence->EndTime = Part->EndTime;
    Evidence->RenewUntil = Part->RenewTill;
    Evidence->SessionKey = Part->Key;
    Evidence->CacheFlags = KRB_CACHE_S4U;

    RtlEnterCriticalSection(&KrbLock);
    New->Evidence = Evidence;
    if (ServiceSession != NULL)
    {
        InterlockedIncrement(&ServiceSession->RefCount);
        New->ServiceSession = ServiceSession;
    }
    RtlLeaveCriticalSection(&KrbLock);

    *Session = New;
    return STATUS_SUCCESS;
}
