/*
 * PROJECT:     ReactOS klist
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lists and purges Kerberos tickets and KDC bindings
 */

#include <stdarg.h>
#include <stdlib.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ntstatus.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <ntsecapi.h>
#include <conutils.h>

#ifndef DS_NETBIOS_ADDRESS
#define DS_NETBIOS_ADDRESS 2
#endif

static HANDLE KlistLsa;
static ULONG KlistPackage;
static LUID KlistLogonId;

static const struct
{
    ULONG Bit;
    PCWSTR Name;
} KlistTicketFlags[] =
{
    { 0x40000000, L"forwardable" },
    { 0x20000000, L"forwarded" },
    { 0x10000000, L"proxiable" },
    { 0x08000000, L"proxy" },
    { 0x04000000, L"may_postdate" },
    { 0x02000000, L"postdated" },
    { 0x01000000, L"invalid" },
    { 0x00800000, L"renewable" },
    { 0x00400000, L"initial" },
    { 0x00200000, L"pre_authent" },
    { 0x00100000, L"hw_authent" },
    { 0x00040000, L"ok_as_delegate" },
    { 0x00010000, L"name_canonicalize" },
};

static const struct
{
    ULONG Bit;
    PCWSTR Name;
} KlistCacheFlags[] =
{
    { 0x0001, L"PRIMARY" },
    { 0x0002, L"DELEGATION" },
    { 0x0004, L"S4U" },
    { 0x0008, L"ASC" },
    { 0x0010, L"ENC-IN-SKEY" },
    { 0x0020, L"X509" },
    { 0x0040, L"FAST" },
    { 0x0080, L"COMPOUND" },
    { 0x0100, L"HUB-PRINCIPAL" },
};

static
PCWSTR
KlistETypeName(
    _In_ LONG EType)
{
    switch (EType)
    {
        case 1:     return L"DES-CBC-CRC";
        case 3:     return L"DES-CBC-MD5";
        case 17:    return L"AES-128-CTS-HMAC-SHA1-96";
        case 18:    return L"AES-256-CTS-HMAC-SHA1-96";
        case 19:    return L"AES-128-CTS-HMAC-SHA256-128";
        case 20:    return L"AES-256-CTS-HMAC-SHA384-192";
        case 23:    return L"RSADSI RC4-HMAC(NT)";
        case 24:    return L"RSADSI RC4-HMAC(NT)(Export)";
        default:    return L"Unknown";
    }
}


static
VOID
KlistPrintTime(
    _In_ PCWSTR Label,
    _In_ PLARGE_INTEGER Time)
{
    FILETIME Utc;
    FILETIME Local;
    SYSTEMTIME St;

    Utc.dwLowDateTime = Time->LowPart;
    Utc.dwHighDateTime = (DWORD)Time->HighPart;

    if (Time->QuadPart == 0 || Time->QuadPart == MAXLONGLONG ||
        !FileTimeToLocalFileTime(&Utc, &Local) || !FileTimeToSystemTime(&Local, &St))
    {
        ConPrintf(StdOut, L"\t%s 0\n", Label);
        return;
    }

    ConPrintf(StdOut, L"\t%s %u/%u/%u %u:%02u:%02u (local)\n",
              Label, St.wMonth, St.wDay, St.wYear, St.wHour, St.wMinute, St.wSecond);
}


static
NTSTATUS
KlistCall(
    _In_reads_bytes_(Length) PVOID Request,
    _In_ ULONG Length,
    _Outptr_opt_ PVOID *Response,
    _Out_opt_ PULONG ResponseLength)
{
    PVOID Reply = NULL;
    ULONG ReplyLength = 0;
    NTSTATUS Protocol = STATUS_SUCCESS;
    NTSTATUS Status;

    Status = LsaCallAuthenticationPackage(KlistLsa, KlistPackage, Request, Length,
                                          &Reply, &ReplyLength, &Protocol);
    if (NT_SUCCESS(Status))
        Status = Protocol;

    if (Response != NULL && NT_SUCCESS(Status))
    {
        *Response = Reply;
        if (ResponseLength != NULL)
            *ResponseLength = ReplyLength;
    }
    else if (Reply != NULL)
    {
        LsaFreeReturnBuffer(Reply);
    }

    return Status;
}


static
VOID
KlistError(
    _In_ PCWSTR What,
    _In_ NTSTATUS Status)
{
    ConPrintf(StdErr, L"%s failed with 0x%lx/0x%lx\n", What, Status, LsaNtStatusToWinError(Status));
}


static
int
KlistTickets(VOID)
{
    KERB_QUERY_TKT_CACHE_REQUEST Request;
    PKERB_QUERY_TKT_CACHE_EX3_RESPONSE Response;
    ULONG Index;
    ULONG Bit;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.MessageType = KerbQueryTicketCacheEx3Message;
    Request.LogonId = KlistLogonId;

    Status = KlistCall(&Request, sizeof(Request), (PVOID *)&Response, NULL);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\nCached Tickets: (%lu)\n", Response->CountOfTickets);

    for (Index = 0; Index < Response->CountOfTickets; Index++)
    {
        PKERB_TICKET_CACHE_INFO_EX3 Ticket = &Response->Tickets[Index];

        ConPrintf(StdOut, L"\n#%lu>\tClient: %wZ @ %wZ\n", Index, &Ticket->ClientName, &Ticket->ClientRealm);
        ConPrintf(StdOut, L"\tServer: %wZ @ %wZ\n", &Ticket->ServerName, &Ticket->ServerRealm);
        ConPrintf(StdOut, L"\tKerbTicket Encryption Type: %s\n", KlistETypeName(Ticket->EncryptionType));
        ConPrintf(StdOut, L"\tTicket Flags 0x%lx ->", Ticket->TicketFlags);
        for (Bit = 0; Bit < ARRAYSIZE(KlistTicketFlags); Bit++)
        {
            if (Ticket->TicketFlags & KlistTicketFlags[Bit].Bit)
                ConPrintf(StdOut, L" %s", KlistTicketFlags[Bit].Name);
        }
        ConPrintf(StdOut, L" \n");
        KlistPrintTime(L"Start Time:", &Ticket->StartTime);
        KlistPrintTime(L"End Time:  ", &Ticket->EndTime);
        KlistPrintTime(L"Renew Time:", &Ticket->RenewTime);
        ConPrintf(StdOut, L"\tSession Key Type: %s\n", KlistETypeName(Ticket->SessionKeyType));
        ConPrintf(StdOut, L"\tCache Flags: 0x%lx ->", Ticket->CacheFlags);
        for (Bit = 0; Bit < ARRAYSIZE(KlistCacheFlags); Bit++)
        {
            if (Ticket->CacheFlags & KlistCacheFlags[Bit].Bit)
                ConPrintf(StdOut, L" %s", KlistCacheFlags[Bit].Name);
        }
        ConPrintf(StdOut, L" \n");
        ConPrintf(StdOut, L"\tKdc Called: %wZ\n", &Ticket->KdcCalled);
    }

    LsaFreeReturnBuffer(Response);
    return 0;
}


static
VOID
KlistPrintExternalName(
    _In_ PCWSTR Label,
    _In_opt_ PKERB_EXTERNAL_NAME Name)
{
    USHORT Index;

    ConPrintf(StdOut, L"%s", Label);
    if (Name != NULL)
    {
        for (Index = 0; Index < Name->NameCount; Index++)
            ConPrintf(StdOut, L"%s%wZ", Index ? L"/" : L"", &Name->Names[Index]);
    }
    ConPrintf(StdOut, L"\n");
}


static
int
KlistTgt(VOID)
{
    KERB_QUERY_TKT_CACHE_REQUEST Request;
    PKERB_RETRIEVE_TKT_RESPONSE Response;
    PKERB_EXTERNAL_TICKET Ticket;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.MessageType = KerbRetrieveTicketMessage;
    Request.LogonId = KlistLogonId;

    Status = KlistCall(&Request, sizeof(Request), (PVOID *)&Response, NULL);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }

    Ticket = &Response->Ticket;
    ConPrintf(StdOut, L"\nCached TGT:\n\n");
    KlistPrintExternalName(L"ServiceName        : ", Ticket->ServiceName);
    KlistPrintExternalName(L"TargetName (SPN)   : ", Ticket->TargetName);
    KlistPrintExternalName(L"ClientName         : ", Ticket->ClientName);
    ConPrintf(StdOut, L"DomainName         : %wZ\n", &Ticket->DomainName);
    ConPrintf(StdOut, L"TargetDomainName   : %wZ\n", &Ticket->TargetDomainName);
    ConPrintf(StdOut, L"AltTargetDomainName: %wZ\n", &Ticket->AltTargetDomainName);
    ConPrintf(StdOut, L"Ticket Flags       : 0x%lx\n", Ticket->TicketFlags);
    ConPrintf(StdOut, L"Session Key        : KeyType 0x%lx - %s\n",
              Ticket->SessionKey.KeyType, KlistETypeName(Ticket->SessionKey.KeyType));
    ConPrintf(StdOut, L"                   : KeyLength %lu -", Ticket->SessionKey.Length);
    for (Index = 0; Index < Ticket->SessionKey.Length; Index++)
        ConPrintf(StdOut, L" %02x", Ticket->SessionKey.Value[Index]);
    ConPrintf(StdOut, L"\n");
    ConPrintf(StdOut, L"StartTime          :");
    KlistPrintTime(L"", &Ticket->StartTime);
    ConPrintf(StdOut, L"EndTime            :");
    KlistPrintTime(L"", &Ticket->EndTime);
    ConPrintf(StdOut, L"RenewUntil         :");
    KlistPrintTime(L"", &Ticket->RenewUntil);
    ConPrintf(StdOut, L"TimeSkew           : %I64d\n", Ticket->TimeSkew.QuadPart);
    ConPrintf(StdOut, L"EncodedTicket      : (size: %lu)\n", Ticket->EncodedTicketSize);

    LsaFreeReturnBuffer(Response);
    return 0;
}


static
int
KlistPurge(VOID)
{
    KERB_PURGE_TKT_CACHE_EX_REQUEST Request;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.MessageType = KerbPurgeTicketCacheExMessage;
    Request.LogonId = KlistLogonId;
    Request.Flags = KERB_PURGE_ALL_TICKETS;

    ConPrintf(StdOut, L"\tDeleting all tickets:\n");
    Status = KlistCall(&Request, sizeof(Request), NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\tTicket(s) purged!\n");
    return 0;
}


static
int
KlistGet(
    _In_ PCWSTR Target)
{
    PKERB_RETRIEVE_TKT_REQUEST Request;
    PKERB_RETRIEVE_TKT_RESPONSE Response;
    USHORT Length = (USHORT)(wcslen(Target) * sizeof(WCHAR));
    ULONG Size = sizeof(*Request) + Length;
    NTSTATUS Status;

    Request = calloc(1, Size);
    if (Request == NULL)
        return 1;

    Request->MessageType = KerbRetrieveEncodedTicketMessage;
    Request->LogonId = KlistLogonId;
    Request->TargetName.Length = Length;
    Request->TargetName.MaximumLength = Length;
    Request->TargetName.Buffer = (PWSTR)(Request + 1);
    RtlCopyMemory(Request + 1, Target, Length);

    Status = KlistCall(Request, Size, (PVOID *)&Response, NULL);
    free(Request);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"Ticket retrieval", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\nA ticket to %s has been retrieved successfully.\n", Target);
    LsaFreeReturnBuffer(Response);
    return KlistTickets();
}


static
int
KlistAddBind(
    _In_ PCWSTR Realm,
    _In_ PCWSTR Kdc)
{
    PKERB_ADD_BINDING_CACHE_ENTRY_EX_REQUEST Request;
    USHORT RealmLength = (USHORT)(wcslen(Realm) * sizeof(WCHAR));
    USHORT KdcLength = (USHORT)(wcslen(Kdc) * sizeof(WCHAR));
    ULONG Size = sizeof(*Request) + RealmLength + KdcLength;
    PUCHAR Strings;
    NTSTATUS Status;

    Request = calloc(1, Size);
    if (Request == NULL)
        return 1;

    Strings = (PUCHAR)(Request + 1);
    Request->MessageType = KerbAddBindingCacheEntryExMessage;
    Request->RealmName.Length = Request->RealmName.MaximumLength = RealmLength;
    Request->RealmName.Buffer = (PWSTR)Strings;
    RtlCopyMemory(Strings, Realm, RealmLength);
    Request->KdcAddress.Length = Request->KdcAddress.MaximumLength = KdcLength;
    Request->KdcAddress.Buffer = (PWSTR)(Strings + RealmLength);
    RtlCopyMemory(Strings + RealmLength, Kdc, KdcLength);
    Request->AddressType = DS_NETBIOS_ADDRESS;

    Status = KlistCall(Request, Size, NULL, NULL);
    free(Request);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }
    return 0;
}


static
int
KlistQueryBind(VOID)
{
    KERB_QUERY_BINDING_CACHE_REQUEST Request;
    PKERB_QUERY_BINDING_CACHE_RESPONSE Response;
    ULONG Index;
    NTSTATUS Status;

    Request.MessageType = KerbQueryBindingCacheMessage;
    Status = KlistCall(&Request, sizeof(Request), (PVOID *)&Response, NULL);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\nThe Kerberos KDC binding cache has been queried successfully.\n");
    ConPrintf(StdOut, L"\nKDC Binding Cache: (%lu)\n", Response->CountOfEntries);
    for (Index = 0; Index < Response->CountOfEntries; Index++)
    {
        PKERB_BINDING_CACHE_ENTRY_DATA Entry = &Response->Entries[Index];

        ConPrintf(StdOut, L"\n#%lu>\tRealmName: %wZ\n", Index, &Entry->RealmName);
        ConPrintf(StdOut, L"\tKDC Address: %wZ\n", &Entry->KdcAddress);
        ConPrintf(StdOut, L"\tKDC Name: %wZ\n", &Entry->KdcName);
        ConPrintf(StdOut, L"\tFlags: 0x%lx\n", Entry->Flags);
        ConPrintf(StdOut, L"\tDC Flags: 0x%lx\n", Entry->DcFlags);
        ConPrintf(StdOut, L"\tCache Flags: 0x%lx\n", Entry->CacheFlags);
    }

    LsaFreeReturnBuffer(Response);
    return 0;
}


static
int
KlistPurgeBind(VOID)
{
    KERB_PURGE_BINDING_CACHE_REQUEST Request;
    NTSTATUS Status;

    Request.MessageType = KerbPurgeBindingCacheMessage;
    Status = KlistCall(&Request, sizeof(Request), NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\nThe Kerberos KDC binding cache has been purged successfully.\n");
    return 0;
}


static
int
KlistSessions(VOID)
{
    PLUID Sessions = NULL;
    ULONG Count = 0;
    ULONG Index;
    NTSTATUS Status;

    Status = LsaEnumerateLogonSessions(&Count, &Sessions);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaEnumerateLogonSessions", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\nCurrent LogonId is %lx:0x%lx\n", KlistLogonId.HighPart, KlistLogonId.LowPart);
    for (Index = 0; Index < Count; Index++)
    {
        PSECURITY_LOGON_SESSION_DATA Data = NULL;

        if (!NT_SUCCESS(LsaGetLogonSessionData(&Sessions[Index], &Data)) || Data == NULL)
            continue;

        ConPrintf(StdOut, L"[%lu] Session %lu %lx:0x%lx %wZ\\%wZ %wZ:%lu\n",
                  Index, Data->Session, Data->LogonId.HighPart, Data->LogonId.LowPart,
                  &Data->LogonDomain, &Data->UserName, &Data->AuthenticationPackage, Data->LogonType);
        LsaFreeReturnBuffer(Data);
    }

    LsaFreeReturnBuffer(Sessions);
    return 0;
}


static
int
KlistKcdCache(VOID)
{
    KERB_QUERY_S4U2PROXY_CACHE_REQUEST Request;
    PKERB_QUERY_S4U2PROXY_CACHE_RESPONSE Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.MessageType = KerbQueryS4U2ProxyCacheMessage;
    Request.LogonId = KlistLogonId;

    Status = KlistCall(&Request, sizeof(Request), (PVOID *)&Response, NULL);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaCallAuthenticationPackage", Status);
        return 1;
    }

    ConPrintf(StdOut, L"\nNumber of entries: %lu\n", Response->CountOfCreds);
    LsaFreeReturnBuffer(Response);
    return 0;
}


static
VOID
KlistUsage(VOID)
{
    ConPrintf(StdOut,
              L"\nUsage: klist [-lh <LogonId.HighPart>] [-li <LogonId.LowPart>] [tickets | tgt | purge | "
              L"sessions | kcd_cache | get <ServiceName> | add_bind <DomainName> <KdcName> | "
              L"query_bind | purge_bind]\n");
}


static
BOOLEAN
KlistConnect(VOID)
{
    LSA_STRING Name;
    LSA_OPERATIONAL_MODE Mode;
    HANDLE Token;
    TOKEN_STATISTICS Stats;
    ULONG Length;
    NTSTATUS Status;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenStatistics, &Stats, sizeof(Stats), &Length))
            KlistLogonId = Stats.AuthenticationId;
        CloseHandle(Token);
    }

    /* A trusted connection lets TCB holders look at other sessions */
    RtlInitString((PSTRING)&Name, "klist");
    Status = LsaRegisterLogonProcess(&Name, &KlistLsa, &Mode);
    if (!NT_SUCCESS(Status))
        Status = LsaConnectUntrusted(&KlistLsa);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaConnectUntrusted", Status);
        return FALSE;
    }

    RtlInitString((PSTRING)&Name, MICROSOFT_KERBEROS_NAME_A);
    Status = LsaLookupAuthenticationPackage(KlistLsa, &Name, &KlistPackage);
    if (!NT_SUCCESS(Status))
    {
        KlistError(L"LsaLookupAuthenticationPackage", Status);
        LsaDeregisterLogonProcess(KlistLsa);
        return FALSE;
    }

    return TRUE;
}


int
wmain(
    _In_ int argc,
    _In_ WCHAR *argv[])
{
    LUID Requested = {0, 0};
    BOOLEAN Explicit = FALSE;
    PCWSTR Command = L"tickets";
    int Index = 1;
    int Result;

    ConInitStdStreams();

    while (Index + 1 < argc && (argv[Index][0] == L'-' || argv[Index][0] == L'/'))
    {
        if (_wcsicmp(argv[Index] + 1, L"li") == 0)
            Requested.LowPart = wcstoul(argv[Index + 1], NULL, 16);
        else if (_wcsicmp(argv[Index] + 1, L"lh") == 0)
            Requested.HighPart = (LONG)wcstoul(argv[Index + 1], NULL, 16);
        else
            break;
        Explicit = TRUE;
        Index += 2;
    }

    if (Index < argc)
        Command = argv[Index++];

    if (_wcsicmp(Command, L"-?") == 0 || _wcsicmp(Command, L"/?") == 0 || _wcsicmp(Command, L"help") == 0)
    {
        KlistUsage();
        return 0;
    }

    if (!KlistConnect())
        return 1;

    if (Explicit)
        KlistLogonId = Requested;

    ConPrintf(StdOut, L"\nCurrent LogonId is %lx:0x%lx\n", KlistLogonId.HighPart, KlistLogonId.LowPart);
    if (Explicit)
        ConPrintf(StdOut, L"Targeted LogonId is %lx:0x%lx\n", Requested.HighPart, Requested.LowPart);
    else
        RtlZeroMemory(&KlistLogonId, sizeof(KlistLogonId));

    if (_wcsicmp(Command, L"tickets") == 0)
        Result = KlistTickets();
    else if (_wcsicmp(Command, L"tgt") == 0)
        Result = KlistTgt();
    else if (_wcsicmp(Command, L"purge") == 0)
        Result = KlistPurge();
    else if (_wcsicmp(Command, L"sessions") == 0)
        Result = KlistSessions();
    else if (_wcsicmp(Command, L"kcd_cache") == 0)
        Result = KlistKcdCache();
    else if (_wcsicmp(Command, L"get") == 0 && Index < argc)
        Result = KlistGet(argv[Index]);
    else if (_wcsicmp(Command, L"add_bind") == 0 && Index + 1 < argc)
        Result = KlistAddBind(argv[Index], argv[Index + 1]);
    else if (_wcsicmp(Command, L"query_bind") == 0)
        Result = KlistQueryBind();
    else if (_wcsicmp(Command, L"purge_bind") == 0)
        Result = KlistPurgeBind();
    else
    {
        KlistUsage();
        Result = 1;
    }

    LsaDeregisterLogonProcess(KlistLsa);
    return Result;
}
